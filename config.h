/* Files silk-guardian will remove upon detecting change in usb state. */
static char *remove_files[] = {
	//"/home/user/privatekey",
	//"/private/ssnumber.pdf",
	NULL,	/* Must be NULL terminated */
};

char *sdmem_argv[] = {
    "/usr/bin/sdmem",
    "-f", "-ll",
};

/* How many times to shred file. The more iterations the longer it takes. */
static char *shredIterations = "3";

/* List of all USB devices you want whitelisted (i.e. ignored) */
static const struct usb_device_id whitelist_table[] = {
	{ USB_DEVICE(0x0000, 0x0000) },
};


/* comment this if normal shutdown isn't fast enough */
/* Slower than kernel_power_off */
#define USE_ORDERLY_SHUTDOWN

/* Uncomment to wipe ram upon shutdown with sdmem */
/* #define WIPE_RAM */

/* Watch Thunderbolt hotplug in addition to USB.
 * OPT-IN: uncomment to enable, build silk-tb-monitor, and run the
 * silk-tb-monitor.service. Pending hardware validation - see
 * THUNDERBOLT-DETECTION.md. Leave commented for USB-only, the historical
 * behaviour. */
/* #define SILK_TB_DETECT */

/* Test-build mode: log what the kill switch would do, but never shred
 * or power off, and never latch (so every event is observable).
 * Uncomment for hardware testing; leave commented for real use. */
/* #define SILK_DRY_RUN */
