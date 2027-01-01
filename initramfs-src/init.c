/*
 * Bring-up PID 1 for OPPO F11 (MT6771) mainline.
 *
 * Built with the kernel's nolibc. It:
 *   - mounts the basic filesystems and installs busybox applets,
 *   - starts a background process that keeps the command-mode DSI panel
 *     refreshed (the kernel has no display driver yet, see
 *     display_kick()); it outlives switch_root, so it keeps working
 *     under systemd too,
 *   - routes the micro-USB data lines to the SoC,
 *   - then runs /boot-root.sh, which mounts the system from userdata and
 *     switch_roots to systemd,
 *   - or, with "f11.shell" on the command line, when /boot-root.sh fails
 *     ("/init shell"), stays here: a root shell on the USB CDC ACM
 *     gadget (/dev/ttyGS0), respawned when it exits, and the USB CDC
 *     ECM interface (usb0) at 172.16.42.1/24. Creating /tmp/continue-boot
 *     from that shell resumes booting.
 *
 * Status goes to /dev/kmsg, so it shows on the fbcon console.
 */
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <sys/mman.h>
#include <sys/wait.h>

#define BUSYBOX		"/bin/busybox"
#define ROOT_SCRIPT	"/boot-root.sh"
#define CONTINUE_FLAG	"/tmp/continue-boot"	/* touch it in the rescue shell */
#define SHELL_TTY	"/dev/ttyGS0"
#define USB_NET_IF	"usb0"
#define USB_NET_IP	"172.16.42.1"

#ifndef TIOCSCTTY
#define TIOCSCTTY	0x540E
#endif

/*
 * The panel (JDI TD4330) runs in DSI command mode: it only shows a new frame
 * when the display engine is told to send one. lk leaves the whole pipeline
 * (OVL -> RDMA -> DSI0) configured and scanning the framebuffer, but nothing
 * in mainline ever triggers a frame. Kick it from here through /dev/mem,
 * the same way the stock driver does (ddp_dsi_trigger + ddp_mutex_enable).
 */
#define DSI0_BASE	0x14014000UL
#define DSI_START	0x000
#define DSI_INTSTA	0x00c
#define DSI_CMDQ_SIZE	0x060
#define DSI_CMDQ0	0x200
#define DSI_BUSY	(1U << 31)
#define DSI_CMD_MEMWR	0x002c3909	/* DCS write_memory_start (0x2c), long pkt */

#define MUTEX_BASE	0x14016000UL
#define MUTEX_CFG	0x008
#define MUTEX_EN(n)	(0x020 + 0x20 * (n))
#define MUTEX_MOD0(n)	(0x030 + 0x20 * (n))
#define MUTEX_DSI0_BIT	(1U << 19)
#define KICK_US		50000		/* 20 frames per second */

/*
 * USB data path. D+/D- on the micro-USB port pass through an analog switch
 * that the VOOC fast-charge MCU shares: GPIO166 ("charging_switch1") high
 * routes them to the MCU, low to the SoC. GPIO97 ("chargerid_switch")
 * connects D- to the charger-ID ADC. The stock charger driver drives both
 * low for normal USB; nothing does that on mainline yet.
 */
#define GPIO_BASE	0x10005000UL
#define GPIO_DIR(p)	(0x000 + 0x10 * ((p) / 32))
#define GPIO_DOUT(p)	(0x100 + 0x10 * ((p) / 32))
#define GPIO_DIN(p)	(0x200 + 0x10 * ((p) / 32))
#define GPIO_MODE(p)	(0x300 + 0x10 * ((p) / 8))
#define GPIO_VOOC_SW1	166
#define GPIO_CHGID_SW	97

#define SSUSB_MAC_BASE	0x11201000UL
#define U3D_MISC_CTRL	0xc84
#define VBUS_FRC_EN	(1U << 0)
#define VBUS_ON		(1U << 1)
#define UDC_STATE	"/sys/class/udc/11201000.usb/state"

static char *const env[] = {
	"PATH=/bin:/sbin:/usr/bin:/usr/sbin",
	"HOME=/root",
	"TERM=vt100",
	"PS1=f11:\\w# ",
	NULL,
};

static int kmsg = -1;

static void klog(const char *msg)
{
	char buf[256];
	int n = 0;
	const char *pfx = "<6>F11-INIT: ";

	while (*pfx && n < (int)sizeof(buf) - 2)
		buf[n++] = *pfx++;
	while (*msg && n < (int)sizeof(buf) - 2)
		buf[n++] = *msg++;
	buf[n++] = '\n';

	if (kmsg >= 0)
		write(kmsg, buf, n);
}

static int exists(const char *path)
{
	int fd = open(path, O_RDONLY | O_NOCTTY);

	if (fd < 0)
		return 0;
	close(fd);
	return 1;
}

/* fork + exec busybox with the given argv; optionally wait for it */
static int run(char *const argv[], int wait_for_it)
{
	int pid = fork();
	int status = 0;

	if (pid == 0) {
		execve(BUSYBOX, argv, env);
		_exit(127);
	}
	if (pid < 0)
		return -1;
	if (wait_for_it)
		waitpid(pid, &status, 0);
	return pid;
}

static volatile unsigned int *dsi, *mtx;
static int mutex_id = -1;

#define R(b, off)	((b)[(off) / 4])

static volatile unsigned int *map_mmio(int fd, unsigned long base)
{
	void *p = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, base);

	return p == MAP_FAILED ? NULL : (volatile unsigned int *)p;
}

static void display_setup(void)
{
	char line[160];
	int fd = open("/dev/mem", O_RDWR | O_SYNC);

	if (fd < 0) {
		klog("display: cannot open /dev/mem");
		return;
	}
	dsi = map_mmio(fd, DSI0_BASE);
	mtx = map_mmio(fd, MUTEX_BASE);
	close(fd);
	if (!dsi || !mtx) {
		klog("display: mmap of DSI/mutex failed");
		dsi = NULL;
		return;
	}
	/* The mutex lk set up for the primary path is the one driving DSI0 */
	for (int n = 0; n < 16 && mutex_id < 0; n++)
		if (R(mtx, MUTEX_MOD0(n)) & MUTEX_DSI0_BIT)
			mutex_id = n;
	snprintf(line, sizeof(line), "display: kicking DSI0 via mutex %d", mutex_id);
	klog(line);
}

/* Push one frame from the framebuffer to the panel */
static void display_kick(void)
{
	if (!dsi || mutex_id < 0)
		return;
	for (int spin = 0; spin < 100000 && (R(dsi, DSI_INTSTA) & DSI_BUSY); spin++)
		;
	R(dsi, DSI_CMDQ0) = DSI_CMD_MEMWR;
	R(dsi, DSI_CMDQ_SIZE) = 1;
	R(mtx, MUTEX_CFG) = 0;
	R(mtx, MUTEX_EN(mutex_id)) = 1;
	R(dsi, DSI_START) = 0;
	R(dsi, DSI_START) = 1;
}

static void read_line(const char *path, char *buf, int len)
{
	int fd = open(path, O_RDONLY | O_NOCTTY);
	int n = fd < 0 ? 0 : read(fd, buf, len - 1);

	if (fd >= 0)
		close(fd);
	if (n < 0)
		n = 0;
	buf[n] = 0;
	for (int i = 0; i < n; i++)
		if (buf[i] == '\n')
			buf[i] = 0;
}

static void log_gpio(volatile unsigned int *g, int p)
{
	char line[160];

	snprintf(line, sizeof(line), "usb: gpio%d mode=%d dir=%d out=%d in=%d", p,
		 (R(g, GPIO_MODE(p)) >> (4 * (p % 8))) & 0xf,
		 (R(g, GPIO_DIR(p)) >> (p % 32)) & 1,
		 (R(g, GPIO_DOUT(p)) >> (p % 32)) & 1,
		 (R(g, GPIO_DIN(p)) >> (p % 32)) & 1);
	klog(line);
}

/* Make pin p a GPIO driving 'val' */
static void gpio_out(volatile unsigned int *g, int p, int val)
{
	unsigned int bit = 1U << (p % 32);

	R(g, GPIO_DOUT(p)) = val ? (R(g, GPIO_DOUT(p)) | bit) : (R(g, GPIO_DOUT(p)) & ~bit);
	R(g, GPIO_MODE(p)) &= ~(0xfU << (4 * (p % 8)));
	R(g, GPIO_DIR(p)) |= bit;
}

static int udc_connected(void)
{
	char st[64];

	read_line(UDC_STATE, st, sizeof(st));
	return st[0] && strcmp(st, "not attached") && strcmp(st, "powered");
}

/*
 * Get the gadget onto the wire: first route D+/D- to the SoC, and only if
 * the host still does not talk to us, force the controller's VBUS-valid.
 */
static void usb_fixup(void)
{
	char line[160], st[64];
	int fd = open("/dev/mem", O_RDWR | O_SYNC);
	volatile unsigned int *gpio, *mac;

	if (fd < 0)
		return;
	gpio = map_mmio(fd, GPIO_BASE);
	mac = map_mmio(fd, SSUSB_MAC_BASE);
	close(fd);
	if (!gpio || !mac) {
		klog("usb: mmap failed");
		return;
	}

	read_line(UDC_STATE, st, sizeof(st));
	snprintf(line, sizeof(line), "usb: udc state '%s', misc_ctrl=0x%x", st,
		 R(mac, U3D_MISC_CTRL));
	klog(line);
	log_gpio(gpio, GPIO_VOOC_SW1);
	log_gpio(gpio, GPIO_CHGID_SW);

	gpio_out(gpio, GPIO_VOOC_SW1, 0);
	gpio_out(gpio, GPIO_CHGID_SW, 0);
	klog("usb: D+/D- switched to SoC (gpio166=0, gpio97=0)");
	log_gpio(gpio, GPIO_VOOC_SW1);
	log_gpio(gpio, GPIO_CHGID_SW);

	for (int i = 0; i < 12 && !udc_connected(); i++)
		usleep(250000);
	read_line(UDC_STATE, st, sizeof(st));
	snprintf(line, sizeof(line), "usb: after switch: udc state '%s'", st);
	klog(line);
	if (udc_connected())
		return;

	R(mac, U3D_MISC_CTRL) |= VBUS_FRC_EN | VBUS_ON;
	for (int i = 0; i < 12 && !udc_connected(); i++)
		usleep(250000);
	read_line(UDC_STATE, st, sizeof(st));
	snprintf(line, sizeof(line), "usb: after forcing VBUS: udc state '%s', misc_ctrl=0x%x",
		 st, R(mac, U3D_MISC_CTRL));
	klog(line);
}

/*
 * Refresh the panel forever from a child process. It is reparented to
 * whatever runs as PID 1, so it survives switch_root; its mappings of
 * the DSI/mutex registers stay valid after the initramfs is freed.
 */
/* True once a KMS driver (mediatek-drm) has registered a DSI connector */
static int kms_display_present(void)
{
	static const char *const paths[] = {
		"/sys/class/drm/card0-DSI-1", "/sys/class/drm/card1-DSI-1",
		"/sys/class/drm/card2-DSI-1",
	};

	for (unsigned int i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
		int fd = open(paths[i], O_RDONLY);

		if (fd >= 0) {
			close(fd);
			return 1;
		}
	}
	return 0;
}

static void start_display_kicker(void)
{
	int pid = fork();

	if (pid != 0) {
		if (pid < 0)
			klog("display: fork failed");
		return;
	}
	setsid();
	if (kms_display_present()) {
		klog("display: a DRM/KMS driver owns DSI, no kicker");
		_exit(0);
	}
	display_setup();
	if (!dsi || mutex_id < 0)
		_exit(1);
	for (int n = 0; ; n++) {
		/* stop once a real display driver takes over (module load) */
		if (n % 20 == 0 && kms_display_present())
			_exit(0);
		display_kick();
		usleep(KICK_US);
	}
}

/* Root shell on the USB serial gadget, as session leader with a ctty */
static int spawn_shell(void)
{
	int pid = fork();

	if (pid == 0) {
		int fd;

		setsid();
		fd = open(SHELL_TTY, O_RDWR);
		if (fd < 0)
			_exit(1);
		ioctl(fd, TIOCSCTTY, 1);
		dup2(fd, 0);
		dup2(fd, 1);
		dup2(fd, 2);
		if (fd > 2)
			close(fd);
		write(1, "\r\nOPPO F11 mainline - busybox shell\r\n", 37);
		execve(BUSYBOX, (char *const[]){ "-sh", NULL }, env);
		_exit(127);
	}
	return pid;
}

int main(int argc, char **argv)
{
	struct utsname u;
	char line[200], cmdline[1024];
	int shell_pid = -1, net_up = 0, tick = 0;
	/* "/init shell": /boot-root.sh gave up; everything below already ran */
	int rescue = argc > 1 && !strcmp(argv[1], "shell");

	if (rescue) {
		kmsg = open("/dev/kmsg", O_WRONLY);
		goto shell;
	}

	mkdir("/dev", 0755);
	mkdir("/proc", 0555);
	mkdir("/sys", 0555);
	mount("devtmpfs", "/dev", "devtmpfs", 0, "");
	mount("proc", "/proc", "proc", 0, "");
	mount("sysfs", "/sys", "sysfs", 0, "");
	mkdir("/dev/pts", 0755);
	mount("devpts", "/dev/pts", "devpts", 0, "");
	mkdir("/tmp", 01777);
	mount("tmpfs", "/tmp", "tmpfs", 0, "");
	mkdir("/root", 0700);
	mkdir("/sbin", 0755);
	mkdir("/usr", 0755);
	mkdir("/usr/bin", 0755);
	mkdir("/usr/sbin", 0755);

	kmsg = open("/dev/kmsg", O_WRONLY);

	klog("================================================");
	klog("hello from mainline userspace on OPPO F11 (MT6771)");
	if (!uname(&u)) {
		snprintf(line, sizeof(line), "kernel %s %s", u.release, u.machine);
		klog(line);
	}

	start_display_kicker();

	if (exists(BUSYBOX)) {
		run((char *const[]){ BUSYBOX, "--install", "-s", NULL }, 1);
		klog("busybox applets installed");
	} else {
		klog("ERROR: no busybox in initramfs");
	}

	usb_fixup();

	read_line("/proc/cmdline", cmdline, sizeof(cmdline));
	if (strstr(cmdline, "f11.shell")) {
		klog("f11.shell on the command line: not booting the system");
	} else if (exists(ROOT_SCRIPT)) {
		klog("handing over to " ROOT_SCRIPT);
		execve(BUSYBOX, (char *const[]){ "sh", ROOT_SCRIPT, NULL }, env);
		klog("ERROR: cannot run " ROOT_SCRIPT);
	}

shell:
	klog("waiting for USB: plug into a PC, then on the PC:");
	klog("  serial shell:  picocom /dev/ttyACM0");
	klog("  network:       ip addr add 172.16.42.2/24 dev <usb-iface>");
	klog("================================================");

	/* Forever: babysit the shell and usb0 */
	for (;;) {
		int st;
		int pid;

		while ((pid = waitpid(-1, &st, WNOHANG)) > 0)
			if (pid == shell_pid) {
				klog("shell exited, respawning");
				shell_pid = -1;
			}

		if (tick % 4 == 0) {
			if (shell_pid < 0 && exists(SHELL_TTY)) {
				shell_pid = spawn_shell();
				snprintf(line, sizeof(line),
					 "shell started on %s (pid %d)", SHELL_TTY, shell_pid);
				klog(line);
			}
			if (!net_up && exists("/sys/class/net/" USB_NET_IF "/address")) {
				run((char *const[]){ "ifconfig", "lo", "127.0.0.1", "up", NULL }, 1);
				run((char *const[]){ "ifconfig", USB_NET_IF, USB_NET_IP,
						     "netmask", "255.255.255.0", "up", NULL }, 1);
				klog(USB_NET_IF " up at " USB_NET_IP);
				net_up = 1;
			}
		}
		/* Rescue shell asked to resume booting the system */
		if (rescue && exists(CONTINUE_FLAG)) {
			klog("resuming system boot");
			/* Free ttyGS0 for serial getty */
			if (shell_pid > 0)
				kill(shell_pid, SIGKILL);
			execve(BUSYBOX, (char *const[]){ "sh", ROOT_SCRIPT, "continue", NULL }, env);
			klog("ERROR: cannot run " ROOT_SCRIPT);
		}
		if (tick % 240 == 0) {
			snprintf(line, sizeof(line), "alive t=%ds", tick / 4);
			klog(line);
		}
		tick++;
		usleep(250000);
	}
	return 0;
}
