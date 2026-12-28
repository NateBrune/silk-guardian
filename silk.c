#define pr_fmt(fmt)	KBUILD_MODNAME ": " fmt

#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/init.h>
#include <linux/usb.h>
#include <linux/reboot.h>
#include <linux/umh.h> /* call_usermodehelper/UMH_WAIT_EXEC, explicit for 6.1+ */
#include <linux/netlink.h>
#include <linux/net.h>
#include <net/netlink.h> /* nlmsg_ok/nlmsg_data/nlmsg_len: kernel-side helpers,
			  * not declared by the <linux/netlink.h> uapi header */
#include <net/net_namespace.h> /* init_net: 6.1.0-54 headers do not pull it in transitively */
#include <linux/capability.h>
#include <linux/string.h>
#include <linux/workqueue.h>
#include <linux/atomic.h>
#include "config.h"
#include "silk-tb-monitor.h"

MODULE_LICENSE("GPL");
MODULE_AUTHOR("Greg Kroah-Hartman and Nate Brune");
MODULE_DESCRIPTION("A module that protects you from having a terrible horrible no good very bad day.");

/*
 * The kill switch: shred the configured files, (optionally) wipe RAM,
 * and power off. Shared by the USB notifier path and the Thunderbolt
 * uevent path below.
 *
 * Fires at most once per module load: the atomic latch stops a device
 * that raises both a USB and a Thunderbolt event (a dock, say) from
 * starting the sequence twice. DRY_RUN builds deliberately do not latch,
 * so every event can be observed while testing.
 */
static atomic_t kill_switch_fired;

static void silk_kill_switch(const char *source)
{
  int i;

#ifdef SILK_DRY_RUN
  /* Test build: report what would happen, take no destructive action. */
  pr_info("DRY RUN: kill switch would fire (%s); not shredding or powering off\n",
	  source);
  return;
#endif

  if (atomic_cmpxchg(&kill_switch_fired, 0, 1) != 0) {
    pr_info("kill switch already fired; ignoring %s event\n", source);
    return;
  }

  pr_info("kill switch triggered (%s): shredding...\n", source);
  for (i = 0; remove_files[i] != NULL; ++i) {
    char *shred_argv[] = {
      "/usr/bin/shred",
      "-f", "-u", "-n",
      shredIterations,
      remove_files[i],
      NULL,
    };
    call_usermodehelper(shred_argv[0], shred_argv,
            NULL, UMH_WAIT_EXEC);
  }
  printk("...done.\n");

  #ifdef WIPE_RAM
    printk("running sdmem");
    call_usermodehelper(sdmem_argv[0], sdmem_argv, NULL, UMH_WAIT_EXEC);
  #endif

  printk("Syncing & powering off.\n");

  #ifdef USE_ORDERLY_SHUTDOWN
    orderly_poweroff(true);
  #else
    kernel_power_off();
  #endif
}

static void panic_time(struct usb_device *usb)
{
  struct device *dev;

  /* The USB notifier runs with the device's (and its ancestors') mutexes
   * held; drop them before the slow shred/power-off sequence. */
  for (dev = &usb->dev; dev; dev = dev->parent)
    mutex_unlock(&dev->mutex);

  silk_kill_switch("USB hotplug");
}

/*
 * returns 0 if no match, 1 if match
 *
 * Taken from drivers/usb/core/driver.c, as it's not exported for our use :(
 */
static int usb_match_device(struct usb_device *dev,
          const struct usb_device_id *id)
{
  if ((id->match_flags & USB_DEVICE_ID_MATCH_VENDOR) &&
      id->idVendor != le16_to_cpu(dev->descriptor.idVendor))
    return 0;

  if ((id->match_flags & USB_DEVICE_ID_MATCH_PRODUCT) &&
      id->idProduct != le16_to_cpu(dev->descriptor.idProduct))
    return 0;

  /* No need to test id->bcdDevice_lo != 0, since 0 is never
     greater than any unsigned number. */
  if ((id->match_flags & USB_DEVICE_ID_MATCH_DEV_LO) &&
      (id->bcdDevice_lo > le16_to_cpu(dev->descriptor.bcdDevice)))
    return 0;

  if ((id->match_flags & USB_DEVICE_ID_MATCH_DEV_HI) &&
      (id->bcdDevice_hi < le16_to_cpu(dev->descriptor.bcdDevice)))
    return 0;

  if ((id->match_flags & USB_DEVICE_ID_MATCH_DEV_CLASS) &&
      (id->bDeviceClass != dev->descriptor.bDeviceClass))
    return 0;

  if ((id->match_flags & USB_DEVICE_ID_MATCH_DEV_SUBCLASS) &&
      (id->bDeviceSubClass != dev->descriptor.bDeviceSubClass))
    return 0;

  if ((id->match_flags & USB_DEVICE_ID_MATCH_DEV_PROTOCOL) &&
      (id->bDeviceProtocol != dev->descriptor.bDeviceProtocol))
    return 0;

  return 1;
}



static void usb_dev_change(struct usb_device *dev)
{
  const struct usb_device_id *dev_id;

  /* Check our whitelist to see if we want to ignore this device */
   unsigned long whitelist_len = sizeof(whitelist_table)/sizeof(whitelist_table[0]);
   int i; // GNU89 standard
   for(i = 0; i < whitelist_len; i++)
   {
      dev_id = &whitelist_table[i];
      if (usb_match_device(dev, dev_id))
      {
         pr_info("Device is ignored\n");
         return;
      }
   }

  /* Not a device we were ignoring, something bad went wrong, panic! */
  panic_time(dev);
}

static int notify(struct notifier_block *self, unsigned long action, void *dev)
{
  switch (action) {
  case USB_DEVICE_ADD:
    /* We added a new device, lets check if its known */
    usb_dev_change(dev);
    break;
  case USB_DEVICE_REMOVE:
    /* A USB device was removed, possibly as security measure */
    usb_dev_change(dev);
    break;
  default:
    break;
  }
  return 0;
}

static struct notifier_block usb_notify = {
  .notifier_call = notify,
};

/*
 * Thunderbolt hotplug detection.
 *
 * The Thunderbolt core has no generic in-module event API and the kernel
 * already owns the NETLINK_KOBJECT_UEVENT socket. A privileged companion
 * daemon observes that userspace multicast protocol and sends a private
 * NETLINK_USERSOCK trigger to this module. The trigger is authenticated
 * with CAP_SYS_ADMIN and contains an exact fixed payload.
 *
 * The netlink input callback may run in atomic context, so it only validates
 * the trigger and queues work; the kill switch runs from a workqueue in
 * process context.
 *
 * Limitation (v1): the compile-time whitelist does not apply here -
 * Thunderbolt devices have no usb_device_id, and which uevent fields
 * identify a device still needs to be captured empirically (see the
 * Hardware validation section of THUNDERBOLT-DETECTION.md). Until then, every
 * Thunderbolt add/remove event fires the kill switch.
 */
#ifdef SILK_TB_DETECT

static struct work_struct tb_hotplug_work;
static struct sock *tb_trigger_sock;

static void tb_hotplug_work_func(struct work_struct *work)
{
  silk_kill_switch("Thunderbolt hotplug");
}

static void tb_trigger_input(struct sk_buff *skb)
{
  struct nlmsghdr *nlh;
  size_t payload_len;

  if (!netlink_capable(skb, CAP_SYS_ADMIN)) {
    pr_warn("Rejected unauthorized Thunderbolt hotplug trigger\n");
    return;
  }

  nlh = nlmsg_hdr(skb);
  if (!nlmsg_ok(nlh, skb->len))
    return;

  payload_len = nlmsg_len(nlh);
  if (payload_len != SILK_TB_TRIGGER_LEN ||
      memcmp(nlmsg_data(nlh), SILK_TB_TRIGGER, SILK_TB_TRIGGER_LEN) != 0)
    return;

  pr_info("Thunderbolt device add/remove uevent received\n");
  schedule_work(&tb_hotplug_work);
}

static struct netlink_kernel_cfg tb_uevent_cfg = {
  .input = tb_trigger_input,
};

#endif /* SILK_TB_DETECT */

static int __init silk_init(void)
{
#ifdef SILK_TB_DETECT
  INIT_WORK(&tb_hotplug_work, tb_hotplug_work_func);
  tb_trigger_sock = netlink_kernel_create(&init_net,
                                          NETLINK_USERSOCK,
                                          &tb_uevent_cfg);
  if (tb_trigger_sock) {
    int ret;

    pr_info("Now watching Thunderbolt devices via the silk-tb-monitor daemon...\n");

    /* Spawn the monitor ourselves: systemd is not required.
     * UMH_WAIT_EXEC returns once the helper has exec'd; a missing or
     * broken binary is reported here and the module keeps running
     * (USB coverage unaffected, Thunderbolt coverage inactive until
     * the monitor is run some other way). The monitor self-exits when
     * this module goes away, so no supervisor is needed. */
    ret = call_usermodehelper(tb_monitor_argv[0], tb_monitor_argv,
                              NULL, UMH_WAIT_EXEC);
    if (ret)
      pr_warn("Could not spawn %s (%d); Thunderbolt coverage is inactive until the monitor is run\n",
              tb_monitor_argv[0], ret);
    else
      pr_info("Spawned %s; it self-exits when this module is unloaded\n",
              tb_monitor_argv[0]);
  } else
    pr_warn("Could not create the Thunderbolt trigger listener; running USB-only\n");
#endif

  usb_register_notify(&usb_notify);
  pr_info("Now watching USB devices...\n");
  return 0;
}
module_init(silk_init);

static void __exit silk_exit(void)
{
  usb_unregister_notify(&usb_notify);
  pr_info("No longer watching USB devices.\n");

#ifdef SILK_TB_DETECT
  if (tb_trigger_sock) {
    netlink_kernel_release(tb_trigger_sock);
    tb_trigger_sock = NULL;
  }
  cancel_work_sync(&tb_hotplug_work);
  pr_info("No longer watching Thunderbolt devices.\n");
#endif
}
module_exit(silk_exit);
