/* SPDX-License-Identifier: LGPL-2.1-or-later */
/* Native UFW1/UFF1 worker for the FPC1511 capacitive fingerprint sensor on
 * Trustonic Kinibi 500a TEE (OPPO F11 / CPH1911).
 *
 * Adapted from denialwm/phonewave services/fingerprint/fpc/fpc-worker.c:
 * talks to the signed FPC1511 TA (04010000000000000000000000000005.tlbin) over
 * /dev/mobicore-user, controls LDO power, reset, and GPIO 10 interrupts via
 * /dev/tee_fp, authorizes enrollment via Denial's root Gatekeeper broker, and
 * persists the TA-encrypted template database under
 * /var/lib/phonewave-fingerprint/fpc/. */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/tee_fp.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "mc_user.h"

#define GOODIX_NATIVE_GROUP 941003u

static volatile sig_atomic_t worker_stopping;

#include "goodix-authorization.h"

#define FPC_TEE_DEVICE		"/dev/mobicore-user"
#define FPC_FP_DEVICE		"/dev/tee_fp"
#define FPC_DB_DIR		"/var/lib/phonewave-fingerprint/fpc"
#define FPC_DB_PATH		FPC_DB_DIR "/user_0.db"
#define FPC_RUNTIME		"/run/phonewave-fingerprint"
#define FPC_SOCKET		FPC_RUNTIME "/worker.sock"
#define FPC_CMD_DEFAULT_LEN	0x70u
#define FPC_DB_CHUNK_MAX	0x7ff50u
#define FPC_MAX_TEMPLATES	20u
#define FPC_SHM_SIZE		0x80000u
#define FPC_TA_MAX_SIZE		(32u * 1024u * 1024u)
#define FPC_WAIT_TIMEOUT_MS	10000

struct __attribute__((packed)) fpc_tci {
	uint8_t cmd;		/* 1 = ctrl (addr: 1=init, 2=deinit), 2 = transfer */
	uint32_t ret;		/* 0 on success */
	uint32_t addr;		/* mapped SVA or ctrl arg */
	uint32_t len;		/* transfer buffer length */
	int32_t status;		/* inner FPC TA status */
};

_Static_assert(sizeof(struct fpc_tci) == 17, "fpc_tci size mismatch");

struct fpc_ctx {
	int tee_fd;
	int fp_fd;
	int ctrl_fd;
	uint32_t session;
	bool session_open;
	struct fpc_tci *tci;
	struct mc_ioctl_map shm_map;
	bool shm_mapped;
	size_t shm_size;
	uint32_t shm_sva;
	uint8_t *shm_buf;
	bool hw_powered;
	bool powered;
	bool bio_ready;
	bool db_loaded;
	bool db_dirty;
	bool broken;
	bool resident;
	FILE *records;
};

static int64_t monotonic_ms(void)
{
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0)
		return 0;
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void resident_notify(const char *msg)
{
	const char *path = getenv("NOTIFY_SOCKET");
	struct sockaddr_un addr = { .sun_family = AF_UNIX };

	if (!path || !*path || strlen(path) >= sizeof(addr.sun_path))
		return;
	size_t len = strlen(path);
	memcpy(addr.sun_path, path, len + 1);
	if (path[0] == '@')
		addr.sun_path[0] = '\0';
	int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0);
	if (fd >= 0) {
		sendto(fd, msg, strlen(msg), MSG_NOSIGNAL,
		       (const struct sockaddr *)&addr,
		       (socklen_t)(offsetof(struct sockaddr_un, sun_path) + len + 1));
		close(fd);
	}
}

static void on_signal(int sig)
{
	(void)sig;
	worker_stopping = 1;
}

static void put32(uint8_t *p, uint32_t v)
{
	memcpy(p, &v, 4);
}

static uint32_t get32(const uint8_t *p)
{
	uint32_t v;
	memcpy(&v, p, 4);
	return v;
}

static uint64_t get64(const uint8_t *p)
{
	uint64_t v;
	memcpy(&v, p, 8);
	return v;
}

static int emit_line(struct fpc_ctx *f, const char *line)
{
	return fprintf(f->records, "%s\n", line) < 0 || fflush(f->records) ? -EPIPE : 0;
}

static bool firmware_ok(const char *path)
{
	if (!path || !*path || !strcmp(path, "-"))
		return false;
	int fw = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fw < 0)
		return false;
	struct stat st;
	bool bad = fstat(fw, &st) || !S_ISREG(st.st_mode) || st.st_uid ||
		   (st.st_mode & 022) || st.st_size <= 0 ||
		   (uint64_t)st.st_size > FPC_TA_MAX_SIZE;
	close(fw);
	return !bad;
}

static int read_firmware_blob(const char *path, void **out_buf, size_t *out_len)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return -errno;
	struct stat st;
	if (fstat(fd, &st) < 0) {
		int e = errno;
		close(fd);
		return -e;
	}
	if (!S_ISREG(st.st_mode) || st.st_uid || (st.st_mode & 022) ||
	    st.st_size <= 0 || (uint64_t)st.st_size > FPC_TA_MAX_SIZE) {
		close(fd);
		return -EACCES;
	}
	size_t total = (size_t)st.st_size;
	uint8_t *buf = malloc(total);
	if (!buf) {
		close(fd);
		return -ENOMEM;
	}
	size_t got = 0;
	while (got < total) {
		ssize_t n = read(fd, buf + got, total - got);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			int e = n < 0 ? errno : EIO;
			free(buf);
			close(fd);
			return -e;
		}
		got += (size_t)n;
	}
	close(fd);
	*out_buf = buf;
	*out_len = total;
	return 0;
}

static int fpc_tci_ctrl(struct fpc_ctx *f, uint32_t arg)
{
	f->tci->cmd = 1;
	f->tci->ret = 0;
	f->tci->addr = arg;
	f->tci->len = 0;
	f->tci->status = 0;
	if (ioctl(f->tee_fd, MC_IO_NOTIFY, (unsigned long)f->session) < 0)
		return -errno;
	struct mc_ioctl_wait w = {
		.sid = f->session,
		.timeout = FPC_WAIT_TIMEOUT_MS,
	};
	if (ioctl(f->tee_fd, MC_IO_WAIT, &w) < 0)
		return -errno;
	return f->tci->ret ? -EIO : f->tci->status;
}

static int fpc_hw_power_on(struct fpc_ctx *f)
{
	if (f->fp_fd < 0) {
		f->fp_fd = open(FPC_FP_DEVICE, O_RDWR | O_CLOEXEC);
		if (f->fp_fd < 0)
			return -errno;
	}
	if (!f->hw_powered) {
		if (ioctl(f->fp_fd, TEE_FP_IOC_ENABLE_POWER) < 0)
			return -errno;
		f->hw_powered = true;
	}
	return 0;
}

static void fpc_hw_power_off(struct fpc_ctx *f)
{
	if (f->hw_powered && f->fp_fd >= 0) {
		ioctl(f->fp_fd, TEE_FP_IOC_DISABLE_POWER);
		f->hw_powered = false;
	}
}

static int fpc_open_session(struct fpc_ctx *f, const char *fw_path)
{
	int rc = fpc_hw_power_on(f);
	if (rc < 0) {
		fprintf(stderr, "fpc1511-worker: enable %s: %s\n", FPC_FP_DEVICE, strerror(-rc));
		return rc;
	}

	void *ta = NULL;
	size_t ta_len = 0;
	rc = read_firmware_blob(fw_path, &ta, &ta_len);
	if (rc < 0) {
		fprintf(stderr, "fpc1511-worker: read %s: %s\n", fw_path, strerror(-rc));
		return rc;
	}

	struct fpc_tci *tci = calloc(1, 64);
	if (!tci) {
		free(ta);
		return -ENOMEM;
	}

	struct mc_ioctl_open_trustlet ot = {
		.buffer = (uint64_t)(uintptr_t)ta,
		.tlen = (uint32_t)ta_len,
		.tci = (uint64_t)(uintptr_t)tci,
		.tcilen = sizeof(*tci),
	};
	if (ioctl(f->tee_fd, MC_IO_OPEN_TRUSTLET, &ot) < 0) {
		rc = -errno;
		fprintf(stderr, "fpc1511-worker: MC_IO_OPEN_TRUSTLET failed: %s\n",
			strerror(-rc));
		free(tci);
		free(ta);
		return rc;
	}
	free(ta);

	f->session = ot.sid;
	f->session_open = true;
	f->tci = tci;

	rc = fpc_tci_ctrl(f, 1);
	if (rc != 0) {
		fprintf(stderr, "fpc1511-worker: tci_ctrl(1) failed: %d\n", rc);
		ioctl(f->tee_fd, MC_IO_CLOSE_SESSION, (unsigned long)f->session);
		f->session_open = false;
		free(f->tci);
		f->tci = NULL;
		return rc < 0 ? rc : -EIO;
	}

	void *shm = NULL;
	if (posix_memalign(&shm, 4096, FPC_SHM_SIZE) != 0 || !shm) {
		(void)fpc_tci_ctrl(f, 2);
		ioctl(f->tee_fd, MC_IO_CLOSE_SESSION, (unsigned long)f->session);
		f->session_open = false;
		free(f->tci);
		f->tci = NULL;
		return -ENOMEM;
	}
	memset(shm, 0, FPC_SHM_SIZE);

	struct mc_ioctl_map map = {
		.sid = f->session,
		.buf = {
			.va = (uint64_t)(uintptr_t)shm,
			.len = FPC_SHM_SIZE,
			.flags = MC_IO_MAP_INPUT_OUTPUT,
		},
	};
	if (ioctl(f->tee_fd, MC_IO_MAP, &map) < 0) {
		rc = -errno;
		fprintf(stderr, "fpc1511-worker: MC_IO_MAP failed: %s\n", strerror(-rc));
		free(shm);
		(void)fpc_tci_ctrl(f, 2);
		ioctl(f->tee_fd, MC_IO_CLOSE_SESSION, (unsigned long)f->session);
		f->session_open = false;
		free(f->tci);
		f->tci = NULL;
		return rc;
	}

	f->shm_map = map;
	f->shm_mapped = true;
	f->shm_sva = (uint32_t)map.buf.sva;
	f->shm_size = FPC_SHM_SIZE;
	f->shm_buf = shm;
	return 0;
}

static void fpc_close_session(struct fpc_ctx *f)
{
	if (f->session_open && f->tci && !f->broken)
		(void)fpc_tci_ctrl(f, 2); /* TA typically exits cleanly with -70 */
	if (f->shm_mapped) {
		(void)ioctl(f->tee_fd, MC_IO_UNMAP, &f->shm_map);
		f->shm_mapped = false;
	}
	if (f->shm_buf) {
		explicit_bzero(f->shm_buf, f->shm_size);
		free(f->shm_buf);
		f->shm_buf = NULL;
	}
	if (f->session_open) {
		ioctl(f->tee_fd, MC_IO_CLOSE_SESSION, (unsigned long)f->session);
		f->session_open = false;
	}
	free(f->tci);
	f->tci = NULL;
}

static int fpc_transfer(struct fpc_ctx *f, void *inner, uint32_t inner_len)
{
	if (!f->session_open || !f->tci || !f->shm_mapped || !f->shm_buf ||
	    inner_len > f->shm_size)
		return -EINVAL;

	memcpy(f->shm_buf, inner, inner_len);
	f->tci->cmd = 2;
	f->tci->ret = 0;
	f->tci->addr = f->shm_sva;
	f->tci->len = inner_len;
	f->tci->status = 0;

	int rc;
	if (ioctl(f->tee_fd, MC_IO_NOTIFY, (unsigned long)f->session) < 0) {
		rc = -errno;
		f->broken = true;
	} else {
		struct mc_ioctl_wait w = {
			.sid = f->session,
			.timeout = FPC_WAIT_TIMEOUT_MS,
		};
		if (ioctl(f->tee_fd, MC_IO_WAIT, &w) < 0) {
			rc = -errno;
			f->broken = true;
		} else if (f->tci->ret != 0) {
			fprintf(stderr, "fpc1511-worker: tci ret=%u\n", f->tci->ret);
			rc = -EIO;
			f->broken = true;
		} else {
			memcpy(inner, f->shm_buf, inner_len);
			rc = f->tci->status;
		}
	}
	explicit_bzero(f->shm_buf, inner_len);
	return rc;
}

static int fpc_simple_cmd(struct fpc_ctx *f, uint32_t target, uint32_t cmd,
			  uint8_t out_buf[FPC_CMD_DEFAULT_LEN])
{
	uint8_t buf[FPC_CMD_DEFAULT_LEN] = { 0 };
	put32(buf + 0, target);
	put32(buf + 4, cmd);
	int rc = fpc_transfer(f, buf, sizeof(buf));
	if (out_buf)
		memcpy(out_buf, buf, sizeof(buf));
	return rc;
}

static int fpc_sensor_cmd(struct fpc_ctx *f, uint32_t cmd)
{
	int rc = fpc_simple_cmd(f, 10, cmd, NULL);
	/* Retry once on transient hardware busy (FPC_ERROR_RESET_HARDWARE / etc.). */
	if (rc < 0) {
		uint32_t u = (uint32_t)rc;
		uint32_t dom = (u >> 26) & 0x1fu;
		int code = rc;
		if (dom != 0 && dom != 0x1fu)
			code = -(int)((u >> 20) & 0x3fu);
		if (code == -17 || code == -14 || code == -13) {
			usleep(10000);
			rc = fpc_simple_cmd(f, 10, cmd, NULL);
		}
	}
	return rc;
}

static void fpc_power_sleep(struct fpc_ctx *f)
{
	if (f->powered) {
		if (f->session_open && !f->broken)
			(void)fpc_sensor_cmd(f, 5);
		f->powered = false;
	}
}

static void fpc_power_off(struct fpc_ctx *f)
{
	fpc_power_sleep(f);
	fpc_hw_power_off(f);
}

static int fpc_power_on(struct fpc_ctx *f)
{
	if (f->powered)
		return 0;
	int rc = fpc_hw_power_on(f);
	if (rc < 0)
		return rc;
	rc = fpc_sensor_cmd(f, 0); /* sensor_init */
	if (rc) {
		fpc_power_off(f);
		return -EIO;
	}
	rc = fpc_sensor_cmd(f, 5); /* sensor_init2 / deep sleep */
	if (rc) {
		fpc_power_off(f);
		return -EIO;
	}
	f->powered = true;
	return 0;
}

static void fpc_drain_irq(struct fpc_ctx *f)
{
	struct pollfd p = { .fd = f->fp_fd, .events = POLLIN };
	uint32_t seq;
	while (poll(&p, 1, 0) > 0 && (p.revents & POLLIN)) {
		if (read(f->fp_fd, &seq, sizeof(seq)) <= 0)
			break;
	}
}

static int read_control_line(struct fpc_ctx *f, char *line, size_t cap, int timeout_ms)
{
	size_t used = 0;
	struct timespec start, now;

	if (clock_gettime(CLOCK_MONOTONIC, &start) < 0)
		return -EIO;

	while (used + 1 < cap) {
		if (worker_stopping)
			return -ECANCELED;
		if (f->resident)
			resident_notify("WATCHDOG=1");
		int wait = timeout_ms;
		if (timeout_ms >= 0) {
			if (clock_gettime(CLOCK_MONOTONIC, &now) < 0)
				return -EIO;
			long elapsed = (now.tv_sec - start.tv_sec) * 1000L +
				       (now.tv_nsec - start.tv_nsec) / 1000000L;
			if (elapsed >= timeout_ms)
				return -ETIMEDOUT;
			wait = (int)(timeout_ms - elapsed);
			if (wait > 500)
				wait = 500;
		} else {
			wait = 500;
		}
		struct pollfd p = { .fd = f->ctrl_fd, .events = POLLIN };
		int r = poll(&p, 1, wait);
		if (r < 0 && errno == EINTR)
			continue;
		if (r < 0)
			return -errno;
		if (!r)
			continue;
		if (p.revents & (POLLERR | POLLNVAL))
			return -EIO;
		char c;
		ssize_t n = read(f->ctrl_fd, &c, 1);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return -ECANCELED;
		if (c == '\n') {
			line[used] = '\0';
			return 0;
		}
		if ((unsigned char)c < ' ' || (unsigned char)c > '~')
			return -EPROTO;
		line[used++] = c;
	}
	return -EOVERFLOW;
}

static int fpc_irq_level(struct fpc_ctx *f)
{
	struct tee_fp_state st = { 0 };
	if (ioctl(f->fp_fd, TEE_FP_IOC_GET_STATE, &st) < 0)
		return -errno;
	return (int)st.irq_level;
}

static int fpc_wait_finger_down(struct fpc_ctx *f, bool allow_suspend)
{
	while (!worker_stopping) {
		int rc = fpc_sensor_cmd(f, 3); /* wait_finger_down_arm */
		if (rc != 0) {
			fprintf(stderr, "fpc1511-worker: arm finger down failed: %d\n", rc);
			return -EIO;
		}
		/* Drain any IRQ edge raised while arming, then check level. */
		fpc_drain_irq(f);
		int lvl = fpc_irq_level(f);
		if (lvl > 0) {
			int qual = fpc_sensor_cmd(f, 11);
			if (qual == 0)
				return 0;
			if (qual < 0) {
				fprintf(stderr, "fpc1511-worker: status_irq failed: %d\n", qual);
				return -EIO;
			}
			usleep(10000);
			continue;
		}

		while (!worker_stopping) {
			if (f->resident)
				resident_notify("WATCHDOG=1");
			struct pollfd p[2] = {
				{ .fd = f->ctrl_fd, .events = POLLIN },
				{ .fd = f->fp_fd, .events = POLLIN },
			};
			int r = poll(p, 2, 500);
			if (r < 0 && errno == EINTR)
				continue;
			if (r < 0)
				return -errno;
			if (!r)
				continue;

			if (p[0].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL)) {
				char cmd[64];
				int cr = read_control_line(f, cmd, sizeof(cmd), 100);
				if (cr < 0)
					return -ECANCELED;
				if (allow_suspend && !strcmp(cmd, "suspend")) {
					fpc_power_off(f);
					if (emit_line(f, "UFW1 suspended") < 0)
						return -EPIPE;
					while (!worker_stopping) {
						cr = read_control_line(f, cmd, sizeof(cmd), -1);
						if (cr < 0)
							return -ECANCELED;
						if (!strcmp(cmd, "resume")) {
							if (fpc_power_on(f) < 0)
								return -EIO;
							if (emit_line(f, "UFW1 resumed") < 0)
								return -EPIPE;
							break;
						}
					}
					break; /* Re-arm finger-down IRQ. */
				}
				return -ECANCELED;
			}

			if (p[1].revents & POLLIN) {
				uint32_t seq;
				if (read(f->fp_fd, &seq, sizeof(seq)) <= 0)
					return -EIO;
				int qual = fpc_sensor_cmd(f, 11); /* status_irq / qualify */
				if (qual == 0)
					return 0;
				if (qual < 0) {
					fprintf(stderr, "fpc1511-worker: status_irq failed: %d\n", qual);
					return -EIO;
				}
				/* qual > 0: not qualified yet / false wakeup, re-arm. */
				usleep(10000);
				break;
			}
		}
	}
	return -ECANCELED;
}

static int fpc_wait_finger_lost(struct fpc_ctx *f, int timeout_ms)
{
	int64_t deadline = timeout_ms >= 0 ? monotonic_ms() + timeout_ms : INT64_MAX;
	int rc = fpc_sensor_cmd(f, 1); /* check_finger_lost */
	if (rc > 0)
		return 0;
	if (rc < 0)
		return -EIO;

	while (!worker_stopping) {
		if (f->resident)
			resident_notify("WATCHDOG=1");
		if (monotonic_ms() >= deadline)
			return -ETIMEDOUT;
		rc = fpc_sensor_cmd(f, 2); /* wait_finger_lost_arm */
		if (rc != 0)
			return -EIO;
		fpc_drain_irq(f);
		if (fpc_irq_level(f) <= 0) {
			struct pollfd p[2] = {
				{ .fd = f->ctrl_fd, .events = POLLIN },
				{ .fd = f->fp_fd, .events = POLLIN },
			};
			int r = poll(p, 2, 200);
			if (r < 0 && errno == EINTR)
				continue;
			if (r < 0)
				return -errno;
			if (p[0].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))
				return -ECANCELED;
			if (p[1].revents & POLLIN) {
				uint32_t seq;
				(void)read(f->fp_fd, &seq, sizeof(seq));
			}
		}
		rc = fpc_sensor_cmd(f, 1); /* check_finger_lost */
		if (rc > 0)
			return 0;
		if (rc < 0)
			return -EIO;
		usleep(10000);
	}
	return -ECANCELED;
}

static int fpc_capture_image(struct fpc_ctx *f)
{
	int rc = 1;
	/* Brief contact settle so fingertip flattens after initial edge IRQ. */
	usleep(20000);
	for (int attempt = 0; attempt < 5 && !worker_stopping; attempt++) {
		/* Stock OPPO F11 HAL calls (10, 12) for fpc_tee_capture_image and
		 * retries transient capture failures (1, 3, 4). */
		rc = fpc_sensor_cmd(f, 12);
		if (rc != 0)
			fprintf(stderr, "fpc1511-worker: capture attempt=%d rc=%d (0x%x)\n",
				attempt, rc, (unsigned)rc);
		if (rc != 1 && rc != 3 && rc != 4)
			break;
		usleep(20000);
	}
	if (rc != 0)
		(void)fpc_sensor_cmd(f, 5); /* return sensor to deep sleep */
	return rc;
}

static int fpc_set_gid(struct fpc_ctx *f, uint32_t gid)
{
	uint8_t buf[FPC_CMD_DEFAULT_LEN] = { 0 };
	put32(buf + 0, 11);
	put32(buf + 4, 10); /* set_gid */
	put32(buf + 8, gid);
	return fpc_transfer(f, buf, sizeof(buf));
}

static int fpc_bio_init(struct fpc_ctx *f)
{
	if (f->bio_ready)
		return 0;

	int rc = fpc_simple_cmd(f, 11, 0, NULL);
	if (rc != 0) {
		fprintf(stderr, "fpc1511-worker: bio_init failed: %d (0x%x)\n", rc, (unsigned)rc);
		return -EIO;
	}
	rc = fpc_simple_cmd(f, 3, 5, NULL);
	if (rc != 0) {
		fprintf(stderr, "fpc1511-worker: init_hw_auth failed: %d (0x%x)\n", rc, (unsigned)rc);
		return -EIO;
	}
	f->bio_ready = true;
	return 0;
}

static int fpc_finish_active_group(struct fpc_ctx *f)
{
	int rc = fpc_simple_cmd(f, 11, 19, NULL); /* load_instance_data */
	if (rc < 0)
		fprintf(stderr, "fpc1511-worker: load_instance_data: %d (0x%x)\n", rc, (unsigned)rc);
	rc = fpc_set_gid(f, 0);
	if (rc != 0) {
		fprintf(stderr, "fpc1511-worker: post-load set_gid failed: %d\n", rc);
		return -EIO;
	}
	return 0;
}

static int fpc_load_empty_db(struct fpc_ctx *f)
{
	int rc = fpc_simple_cmd(f, 11, 7, NULL);
	if (rc != 0)
		return -EIO;
	return fpc_finish_active_group(f);
}

static int fpc_load_db(struct fpc_ctx *f)
{
	if (f->db_loaded)
		return 0;
	struct stat st;
	if (stat(FPC_DB_PATH, &st) < 0) {
		if (errno != ENOENT)
			return -errno;
		int rc = fpc_load_empty_db(f);
		if (!rc)
			f->db_loaded = true;
		return rc;
	}
	if (st.st_size == 0) {
		int rc = fpc_load_empty_db(f);
		if (!rc)
			f->db_loaded = true;
		return rc;
	}

	size_t total = (size_t)st.st_size;
	if (total > 16u * 1024u * 1024u)
		return -EFBIG;

	uint8_t *blob = malloc(total);
	if (!blob)
		return -ENOMEM;

	int fd = open(FPC_DB_PATH, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0) {
		int e = errno;
		free(blob);
		return -e;
	}
	size_t got = 0;
	while (got < total) {
		ssize_t n = read(fd, blob + got, total - got);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			close(fd);
			free(blob);
			return -EIO;
		}
		got += (size_t)n;
	}
	close(fd);

	uint8_t init_buf[FPC_CMD_DEFAULT_LEN] = { 0 };
	put32(init_buf + 0, 4);
	put32(init_buf + 4, 14); /* db_transfer_init */
	put32(init_buf + 12, 1); /* is_load = 1 */
	put32(init_buf + 16, (uint32_t)total);
	int rc = fpc_transfer(f, init_buf, sizeof(init_buf));
	if (rc < 0) {
		(void)fpc_simple_cmd(f, 4, 15, NULL);
		memset(init_buf, 0, sizeof(init_buf));
		put32(init_buf + 0, 4);
		put32(init_buf + 4, 14);
		put32(init_buf + 12, 1);
		put32(init_buf + 16, (uint32_t)total);
		rc = fpc_transfer(f, init_buf, sizeof(init_buf));
	}
	if (rc < 0) {
		free(blob);
		fprintf(stderr, "fpc1511-worker: db load init failed: %d\n", rc);
		return -EIO;
	}

	uint32_t max_chunk = total < FPC_DB_CHUNK_MAX ? (uint32_t)total : FPC_DB_CHUNK_MAX;
	uint8_t *cbuf = calloc(1, max_chunk + FPC_CMD_DEFAULT_LEN);
	if (!cbuf) {
		free(blob);
		(void)fpc_simple_cmd(f, 4, 15, NULL);
		return -ENOMEM;
	}

	uint32_t off = 0;
	uint32_t rem = (uint32_t)total;
	int err = 0;
	while (rem > 0) {
		uint32_t chunk = rem < FPC_DB_CHUNK_MAX ? rem : FPC_DB_CHUNK_MAX;
		put32(cbuf + 0, 4);
		put32(cbuf + 4, 17); /* db_load_chunk */
		put32(cbuf + 8, chunk);
		memcpy(cbuf + 12, blob + off, chunk);
		rc = fpc_transfer(f, cbuf, max_chunk + FPC_CMD_DEFAULT_LEN);
		if (rc < 0 || (uint32_t)rc != rem - chunk) {
			fprintf(stderr, "fpc1511-worker: db load chunk failed: rc=%d want=%u\n",
				rc, rem - chunk);
			err = -EIO;
			break;
		}
		off += chunk;
		rem = (uint32_t)rc;
	}

	free(cbuf);
	free(blob);

	int frc = fpc_simple_cmd(f, 4, 15, NULL); /* db_transfer_finish */
	if (err || frc < 0) {
		fprintf(stderr, "fpc1511-worker: db load finish failed: err=%d frc=%d\n", err, frc);
		return err ? err : -EIO;
	}
	int g_rc = fpc_finish_active_group(f);
	if (!g_rc)
		f->db_loaded = true;
	return g_rc;
}

static int fpc_store_db(struct fpc_ctx *f)
{
	uint8_t sz_buf[FPC_CMD_DEFAULT_LEN] = { 0 };
	int rc = fpc_simple_cmd(f, 4, 6, sz_buf); /* get_db_size */
	if (rc < 0) {
		fprintf(stderr, "fpc1511-worker: get_db_size failed: %d\n", rc);
		return -EIO;
	}
	uint32_t total = get32(sz_buf + 8);
	if (total == 0) {
		unlink(FPC_DB_PATH);
		return 0;
	}
	if (total > 16u * 1024u * 1024u)
		return -EFBIG;

	uint8_t init_buf[FPC_CMD_DEFAULT_LEN] = { 0 };
	put32(init_buf + 0, 4);
	put32(init_buf + 4, 14); /* db_transfer_init */
	put32(init_buf + 12, 0); /* is_load = 0 (store) */
	put32(init_buf + 16, total);
	rc = fpc_transfer(f, init_buf, sizeof(init_buf));
	if (rc < 0) {
		(void)fpc_simple_cmd(f, 4, 15, NULL);
		memset(init_buf, 0, sizeof(init_buf));
		put32(init_buf + 0, 4);
		put32(init_buf + 4, 14);
		put32(init_buf + 12, 0);
		put32(init_buf + 16, total);
		rc = fpc_transfer(f, init_buf, sizeof(init_buf));
	}
	if (rc < 0) {
		fprintf(stderr, "fpc1511-worker: db store init failed: %d\n", rc);
		return -EIO;
	}

	uint8_t *blob = malloc(total);
	if (!blob) {
		(void)fpc_simple_cmd(f, 4, 15, NULL);
		return -ENOMEM;
	}

	uint32_t max_chunk = total < FPC_DB_CHUNK_MAX ? total : FPC_DB_CHUNK_MAX;
	uint8_t *cbuf = calloc(1, max_chunk + FPC_CMD_DEFAULT_LEN);
	if (!cbuf) {
		free(blob);
		(void)fpc_simple_cmd(f, 4, 15, NULL);
		return -ENOMEM;
	}

	uint32_t off = 0;
	uint32_t rem = total;
	int err = 0;
	while (rem > 0) {
		uint32_t chunk = rem < FPC_DB_CHUNK_MAX ? rem : FPC_DB_CHUNK_MAX;
		put32(cbuf + 0, 4);
		put32(cbuf + 4, 16); /* db_store_chunk */
		put32(cbuf + 8, chunk);
		rc = fpc_transfer(f, cbuf, max_chunk + FPC_CMD_DEFAULT_LEN);
		if (rc < 0 || (uint32_t)rc != rem - chunk) {
			fprintf(stderr, "fpc1511-worker: db store chunk failed: rc=%d want=%u\n",
				rc, rem - chunk);
			err = -EIO;
			break;
		}
		memcpy(blob + off, cbuf + 12, chunk);
		off += chunk;
		rem = (uint32_t)rc;
	}

	free(cbuf);
	int frc = fpc_simple_cmd(f, 4, 15, NULL); /* db_transfer_finish */
	if (err || frc < 0) {
		fprintf(stderr, "fpc1511-worker: db store finish failed: err=%d frc=%d\n", err, frc);
		free(blob);
		return err ? err : -EIO;
	}

	mkdir("/var/lib/phonewave-fingerprint", 0700);
	mkdir(FPC_DB_DIR, 0700);

	char tmp_path[256];
	snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", FPC_DB_PATH);
	int fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0) {
		int e = errno;
		free(blob);
		return -e;
	}
	size_t put = 0;
	while (put < total) {
		ssize_t n = write(fd, blob + put, total - put);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			err = errno ? -errno : -EIO;
			break;
		}
		put += (size_t)n;
	}
	if (!err && fsync(fd) < 0)
		err = -errno;
	close(fd);
	free(blob);

	if (err || rename(tmp_path, FPC_DB_PATH) < 0) {
		if (!err)
			err = -errno;
		unlink(tmp_path);
		return err;
	}
	return 0;
}

static int fpc_get_finger_ids(struct fpc_ctx *f, uint32_t ids[FPC_MAX_TEMPLATES],
			      uint32_t *count_out)
{
	uint8_t buf[FPC_CMD_DEFAULT_LEN] = { 0 };
	put32(buf + 0, 11);
	put32(buf + 4, 8); /* get_finger_ids */
	put32(buf + 8, FPC_MAX_TEMPLATES);
	int rc = fpc_transfer(f, buf, sizeof(buf));
	if (rc != 0)
		return -EIO;
	uint32_t cnt = get32(buf + 8);
	if (cnt > FPC_MAX_TEMPLATES)
		cnt = FPC_MAX_TEMPLATES;
	for (uint32_t i = 0; i < cnt; i++)
		ids[i] = get32(buf + 12 + i * 4);
	*count_out = cnt;
	return 0;
}

static int fpc_authorize(struct fpc_ctx *f)
{
	uint8_t buf[FPC_CMD_DEFAULT_LEN] = { 0 };
	int rc = fpc_simple_cmd(f, 3, 2, buf); /* get_enrol_challenge */
	if (rc != 0) {
		fprintf(stderr, "fpc1511-worker: get_enrol_challenge failed: %d\n", rc);
		return -EIO;
	}
	uint64_t challenge = get64(buf + 8);
	if (!challenge)
		return -EPROTO;

	uint8_t hat[69] = { 0 };
	if (authorization_available()) {
		rc = worker_authorize(NULL, challenge, hat);
	} else {
		if (fprintf(f->records, "UFW1 challenge %llu\n",
			    (unsigned long long)challenge) < 0 ||
		    fflush(f->records))
			return -EPIPE;
		char line[16];
		rc = read_control_line(f, line, sizeof(line), 30000);
		if (!rc && strcmp(line, "hat"))
			rc = -ENOKEY;
		size_t used = 0;
		int64_t deadline = monotonic_ms() + 30000;
		while (!rc && used < sizeof(hat)) {
			if (worker_stopping) {
				rc = -ECANCELED;
				break;
			}
			if (f->resident)
				resident_notify("WATCHDOG=1");
			int64_t rem = deadline - monotonic_ms();
			if (rem <= 0) {
				rc = -ETIMEDOUT;
				break;
			}
			struct pollfd p = { .fd = f->ctrl_fd, .events = POLLIN };
			int r = poll(&p, 1, rem > 500 ? 500 : (int)rem);
			if (r < 0 && errno == EINTR)
				continue;
			if (r < 0) {
				rc = -errno;
				break;
			}
			if (!r)
				continue;
			ssize_t n = read(f->ctrl_fd, hat + used, sizeof(hat) - used);
			if (n < 0 && errno == EINTR)
				continue;
			if (n <= 0)
				rc = -ENOKEY;
			else
				used += (size_t)n;
		}
	}
	if (rc) {
		explicit_bzero(hat, sizeof(hat));
		return rc;
	}

	uint8_t auth_buf[12 + sizeof(hat)] = { 0 };
	put32(auth_buf + 0, 3);
	put32(auth_buf + 4, 3); /* authorize_enrol */
	put32(auth_buf + 8, (uint32_t)sizeof(hat));
	memcpy(auth_buf + 12, hat, sizeof(hat));
	rc = fpc_transfer(f, auth_buf, sizeof(auth_buf));
	explicit_bzero(hat, sizeof(hat));
	explicit_bzero(auth_buf, sizeof(auth_buf));
	if (rc != 0) {
		fprintf(stderr, "fpc1511-worker: authorize_enrol refused: %d\n", rc);
		return -EACCES;
	}
	return 0;
}

static int do_enroll(struct fpc_ctx *f)
{
	int rc = fpc_power_on(f);
	if (rc)
		return rc;
	rc = fpc_bio_init(f);
	if (rc)
		return rc;
	rc = fpc_load_db(f);
	if (rc)
		return rc;
	(void)fpc_simple_cmd(f, 3, 1, NULL); /* set_auth_challenge(0) */
	rc = fpc_authorize(f);
	if (rc)
		return rc;
	rc = fpc_simple_cmd(f, 11, 1, NULL); /* begin_enrol */
	if (rc != 0) {
		fprintf(stderr, "fpc1511-worker: begin_enrol failed: %d\n", rc);
		return -EIO;
	}

	rc = emit_line(f, "UFW1 prepared");
	if (rc)
		goto abort_enrol;

	uint32_t total = 0;
	uint32_t prev_rem = UINT32_MAX;
	uint32_t last_rem = 1;
	uint32_t fid = 0;

	for (int iter = 0; iter < 100 && !worker_stopping; iter++) {
		char cmd[64];
		rc = read_control_line(f, cmd, sizeof(cmd), 120000);
		if (rc)
			goto abort_enrol;
		if (strcmp(cmd, "capture")) {
			rc = -EPROTO;
			goto abort_enrol;
		}

		rc = fpc_wait_finger_down(f, false);
		if (rc)
			goto abort_enrol;

		int cap = fpc_capture_image(f);
		rc = emit_line(f, "UFW1 captured");
		if (rc)
			goto abort_enrol;

		uint32_t sample_code = 3;
		uint32_t rem = last_rem;

		if (cap == 0) {
			uint8_t ebuf[FPC_CMD_DEFAULT_LEN] = { 0 };
			int er = fpc_simple_cmd(f, 11, 2, ebuf); /* enrol */
			if (er < 0) {
				fprintf(stderr, "fpc1511-worker: enrol error: %d\n", er);
				rc = -EIO;
				goto abort_enrol;
			}
			rem = get32(ebuf + 8);
			fprintf(stderr, "fpc1511-worker: enroll cap=%d er=%d rem=%u u3=0x%x u4=0x%x\n",
				cap, er, rem, get32(ebuf + 12), get32(ebuf + 16));
			if (er == 0) {
				rem = 0;
				if (total == 0)
					total = 1;
				sample_code = 0;
			} else if (er == 1 || (prev_rem != UINT32_MAX && rem < prev_rem)) {
				if (total == 0)
					total = rem + 1;
				if (total > 100)
					total = 100;
				sample_code = 0;
			} else {
				if (total == 0)
					total = rem ? rem + 1 : 10;
				sample_code = 3;
			}
			prev_rem = rem;
			last_rem = rem;
		} else if (total == 0) {
			total = 10;
			rem = 10;
		}

		if (fprintf(f->records, "UFW1 sample %u %u 0 %u\n",
			    sample_code, rem, total) < 0 ||
		    fflush(f->records)) {
			rc = -EPIPE;
			goto abort_enrol;
		}

		rc = read_control_line(f, cmd, sizeof(cmd), 10000);
		if (rc)
			goto abort_enrol;
		if (strcmp(cmd, "finish")) {
			rc = -EPROTO;
			goto abort_enrol;
		}

		if (sample_code == 0 && rem == 0) {
			uint8_t end_buf[FPC_CMD_DEFAULT_LEN] = { 0 };
			int end_rc = fpc_simple_cmd(f, 11, 3, end_buf); /* end_enrol */
			if (end_rc != 0) {
				fprintf(stderr, "fpc1511-worker: end_enrol failed: %d\n", end_rc);
				return -EIO;
			}
			fid = get32(end_buf + 8);
			if (fid == 0)
				return -EIO;
			rc = fpc_store_db(f);
			if (rc)
				return rc;
			if (!f->resident)
				fpc_power_sleep(f);
			else
				(void)fpc_sensor_cmd(f, 5);
			rc = emit_line(f, "UFW1 cleaned");
			if (rc)
				return rc;
			if (fprintf(f->records, "UFF1 result 0 %u\n", fid) < 0 ||
			    fflush(f->records))
				return -EPIPE;
			return 0;
		}

		rc = fpc_wait_finger_lost(f, -1);
		if (rc)
			goto abort_enrol;
		rc = emit_line(f, "UFW1 idle");
		if (rc)
			goto abort_enrol;
	}
	rc = -ECANCELED;
abort_enrol:
	(void)fpc_simple_cmd(f, 11, 3, NULL); /* clean up partial enroll */
	if (f->resident)
		(void)fpc_sensor_cmd(f, 5);
	return rc;
}

static int do_verify(struct fpc_ctx *f)
{
	int rc = fpc_power_on(f);
	if (rc)
		return rc;
	rc = fpc_bio_init(f);
	if (rc)
		return rc;
	rc = fpc_load_db(f);
	if (rc)
		return rc;
	(void)fpc_simple_cmd(f, 3, 1, NULL); /* set_auth_challenge(0) */

	rc = emit_line(f, "UFW1 standby");
	if (rc)
		return rc;

	rc = fpc_wait_finger_down(f, true);
	if (rc)
		return rc;

	rc = emit_line(f, "UFW1 down");
	if (rc)
		return rc;

	char cmd[64];
	for (;;) {
		rc = read_control_line(f, cmd, sizeof(cmd), 15000);
		if (rc)
			return rc;
		if (!strcmp(cmd, "suspend")) {
			rc = emit_line(f, "UFW1 suspend-busy");
			if (rc)
				return rc;
			continue;
		}
		if (strcmp(cmd, "capture"))
			return -EPROTO;
		break;
	}

	int cap = 1;
	uint32_t code = 1;
	uint32_t fid = 0;
	uint32_t ir_u3 = 0, ir_u4 = 0;
	int ir = -999;

	for (int vtry = 0; vtry < 3 && !worker_stopping; vtry++) {
		if (vtry > 0)
			usleep(25000);
		cap = fpc_capture_image(f);
		if (vtry == 0) {
			rc = emit_line(f, "UFW1 captured");
			if (rc)
				return rc;
		}
		code = 1;
		fid = 0;
		ir_u3 = 0;
		ir_u4 = 0;
		ir = -999;

		if (cap == 0) {
			uint8_t ibuf[FPC_CMD_DEFAULT_LEN] = { 0 };
			ir = fpc_simple_cmd(f, 11, 4, ibuf); /* identify */
			ir_u3 = get32(ibuf + 12);
			ir_u4 = get32(ibuf + 16);
			if (ir == 0) {
				fid = get32(ibuf + 8);
				if (fid != 0) {
					code = 0;
					uint8_t ubuf[FPC_CMD_DEFAULT_LEN] = { 0 };
					if (fpc_simple_cmd(f, 11, 5, ubuf) == 0 &&
					    get32(ubuf + 8) != 0) {
						if (f->resident)
							f->db_dirty = true;
						else
							(void)fpc_store_db(f);
					}
					break;
				}
				/* Full coverage wrong finger: reject immediately. */
				if (ir_u3 >= 95)
					break;
			} else if (ir > 0) {
				code = 3;
			} else {
				break;
			}
		} else {
			code = 3;
		}
		/* Retry only on capture miss, motion/too-fast (ir=4), or partial coverage. */
		if (cap < 0)
			break;
	}
	fprintf(stderr, "fpc1511-worker: verify cap=%d ir=%d fid=%u u3=0x%x u4=0x%x code=%u\n",
		cap, ir, fid, ir_u3, ir_u4, code);

	if (fprintf(f->records, "UFW1 sample %u 0 %u 0\n", code, fid) < 0 ||
	    fflush(f->records))
		return -EPIPE;

	rc = read_control_line(f, cmd, sizeof(cmd), 10000);
	if (rc)
		return rc;
	if (strcmp(cmd, "finish"))
		return -EPROTO;

	/* On mismatch, wait briefly for lift so the next verify does not immediately re-trigger. */
	if (code != 0 && !worker_stopping)
		(void)fpc_wait_finger_lost(f, 2500);

	if (!f->resident)
		fpc_power_sleep(f);
	else
		(void)fpc_sensor_cmd(f, 5);
	rc = emit_line(f, "UFW1 cleaned");
	if (rc)
		return rc;
	if (fprintf(f->records, "UFF1 result %u %u\n", code, fid) < 0 ||
	    fflush(f->records))
		return -EPIPE;
	return 0;
}

static int fpc_operate(struct fpc_ctx *f, const char *op, uint32_t id)
{
	int rc = 0;

	if (!strcmp(op, "probe") || !strcmp(op, "open")) {
		if (f->fp_fd < 0) {
			f->fp_fd = open(FPC_FP_DEVICE, O_RDWR | O_CLOEXEC);
			if (f->fp_fd < 0)
				return -errno;
		}
		/* fpc_power_on validates SPI0 sensor ID via TA command (10, 0). */
		rc = fpc_power_on(f);
		if (!rc && !strcmp(op, "open")) {
			rc = fpc_bio_init(f);
			if (!rc)
				rc = fpc_load_db(f);
		}
		if (!f->resident)
			fpc_power_sleep(f);
		if (!rc)
			rc = emit_line(f, "UFF1 result 0 0");
	} else if (!strcmp(op, "list")) {
		rc = fpc_power_on(f);
		if (!rc)
			rc = fpc_bio_init(f);
		if (!rc)
			rc = fpc_load_db(f);
		if (!rc) {
			uint32_t ids[FPC_MAX_TEMPLATES] = { 0 };
			uint32_t cnt = 0;
			rc = fpc_get_finger_ids(f, ids, &cnt);
			for (uint32_t i = 0; !rc && i < cnt; i++) {
				if (fprintf(f->records, "UFF1 item %u\n", ids[i]) < 0)
					rc = -EPIPE;
			}
		}
		if (!f->resident)
			fpc_power_sleep(f);
		if (!rc)
			rc = emit_line(f, "UFF1 result 0 0");
	} else if (!strcmp(op, "delete")) {
		if (!id)
			return -EINVAL;
		rc = fpc_power_on(f);
		if (!rc)
			rc = fpc_bio_init(f);
		if (!rc)
			rc = fpc_load_db(f);
		if (!rc) {
			uint8_t dbuf[FPC_CMD_DEFAULT_LEN] = { 0 };
			put32(dbuf + 0, 11);
			put32(dbuf + 4, 9); /* delete_template */
			put32(dbuf + 8, id);
			if (fpc_transfer(f, dbuf, sizeof(dbuf)) != 0)
				rc = -EIO;
		}
		if (!rc)
			rc = fpc_store_db(f);
		if (!f->resident)
			fpc_power_sleep(f);
		if (!rc)
			rc = emit_line(f, "UFF1 result 0 0");
	} else if (!strcmp(op, "enroll")) {
		if (f->fp_fd < 0) {
			f->fp_fd = open(FPC_FP_DEVICE, O_RDWR | O_CLOEXEC);
			if (f->fp_fd < 0)
				return -errno;
		}
		rc = do_enroll(f);
	} else if (!strcmp(op, "verify")) {
		if (f->fp_fd < 0) {
			f->fp_fd = open(FPC_FP_DEVICE, O_RDWR | O_CLOEXEC);
			if (f->fp_fd < 0)
				return -errno;
		}
		rc = do_verify(f);
	} else {
		return -EINVAL;
	}

	return rc;
}

static bool runtime_private(void)
{
	struct stat d;
	return !lstat(FPC_RUNTIME, &d) && S_ISDIR(d.st_mode) && !d.st_uid && !(d.st_mode & 077);
}

static int resident_write(int fd, const void *data, size_t size)
{
	const uint8_t *p = data;
	while (size) {
		ssize_t n = write(fd, p, size);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			return -1;
		p += (size_t)n;
		size -= (size_t)n;
	}
	return 0;
}

static int parse_template_id(const char *s, uint32_t *id_out)
{
	if (!s || !*s || s[0] == '0')
		return -EINVAL;
	char *end;
	errno = 0;
	unsigned long v = strtoul(s, &end, 10);
	if (errno || *end || !v || v > UINT32_MAX)
		return -EINVAL;
	*id_out = (uint32_t)v;
	return 0;
}

static int resident_parse_request(const char *line, char op_out[16], uint32_t *id_out)
{
	*id_out = 0;
	if (strncmp(line, "UFFC1 ", 6) != 0)
		return -EINVAL;
	const char *rest = line + 6;
	const char *sp = strchr(rest, ' ');
	if (!sp) {
		if (strlen(rest) >= 16)
			return -EINVAL;
		strcpy(op_out, rest);
		if (!strcmp(op_out, "probe") || !strcmp(op_out, "open") ||
		    !strcmp(op_out, "list") || !strcmp(op_out, "enroll") ||
		    !strcmp(op_out, "verify"))
			return 0;
		return -EINVAL;
	}
	size_t olen = (size_t)(sp - rest);
	if (olen >= 16)
		return -EINVAL;
	memcpy(op_out, rest, olen);
	op_out[olen] = '\0';
	if (strcmp(op_out, "delete") != 0)
		return -EINVAL;
	return parse_template_id(sp + 1, id_out);
}

static int resident_serve(const char *fw_path)
{
	if (!runtime_private()) {
		fprintf(stderr, "fpc1511-worker: %s is missing or not root-only\n", FPC_RUNTIME);
		return 1;
	}

	int64_t t0 = monotonic_ms();
	struct fpc_ctx f = {
		.tee_fd = -1,
		.fp_fd = -1,
		.ctrl_fd = -1,
		.resident = true,
	};

	f.tee_fd = open(FPC_TEE_DEVICE, O_RDWR | O_CLOEXEC);
	if (f.tee_fd < 0) {
		fprintf(stderr, "fpc1511-worker: open %s: %s\n", FPC_TEE_DEVICE, strerror(errno));
		return 1;
	}
	if (fpc_open_session(&f, fw_path) < 0) {
		fpc_hw_power_off(&f);
		if (f.fp_fd >= 0)
			close(f.fp_fd);
		close(f.tee_fd);
		return 1;
	}
	if (fpc_power_on(&f) || fpc_bio_init(&f) || fpc_load_db(&f)) {
		fprintf(stderr, "fpc1511-worker: resident session init failed\n");
		fpc_power_off(&f);
		close(f.fp_fd);
		fpc_close_session(&f);
		close(f.tee_fd);
		return 1;
	}

	int listener = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (listener < 0) {
		fpc_power_off(&f);
		close(f.fp_fd);
		fpc_close_session(&f);
		close(f.tee_fd);
		return 1;
	}

	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	memcpy(addr.sun_path, FPC_SOCKET, sizeof(FPC_SOCKET));
	struct stat owned;
	bool bound = false;
	int ret = 1;

	unlink(FPC_SOCKET);
	if (bind(listener, (struct sockaddr *)&addr, sizeof(addr)) || lstat(FPC_SOCKET, &owned))
		goto done;
	bound = true;
	if (chmod(FPC_SOCKET, 0600) || listen(listener, 4))
		goto done;

	fprintf(stderr, "FPC1511 resident session ready after %lld ms\n",
		(long long)(monotonic_ms() - t0));
	resident_notify("READY=1\nSTATUS=Holding the FPC1511 session; sensor asleep between requests");

	while (!worker_stopping) {
		resident_notify("WATCHDOG=1");
		struct pollfd p = { .fd = listener, .events = POLLIN };
		int ready = poll(&p, 1, 1000);
		if (ready < 0 && errno == EINTR)
			continue;
		if (ready < 0 || (p.revents & (POLLERR | POLLHUP | POLLNVAL)))
			goto done;
		if (!ready)
			continue;

		int client = accept4(listener, NULL, NULL, SOCK_CLOEXEC);
		if (client < 0) {
			if (errno == EINTR)
				continue;
			goto done;
		}
		struct ucred peer;
		socklen_t psz = sizeof(peer);
		if (getsockopt(client, SOL_SOCKET, SO_PEERCRED, &peer, &psz) ||
		    psz != sizeof(peer) || peer.uid) {
			close(client);
			continue;
		}

		f.ctrl_fd = client;
		char line[80];
		char op[16];
		uint32_t id = 0;
		if (read_control_line(&f, line, sizeof(line), 2000) ||
		    resident_parse_request(line, op, &id)) {
			close(client);
			f.ctrl_fd = -1;
			continue;
		}
		int dup_fd = dup(client);
		if (dup_fd < 0) {
			close(client);
			f.ctrl_fd = -1;
			continue;
		}
		FILE *records = fdopen(dup_fd, "w");
		if (!records) {
			close(dup_fd);
			close(client);
			f.ctrl_fd = -1;
			continue;
		}
		f.records = records;
		(void)fpc_operate(&f, op, id);
		fclose(records);
		f.records = NULL;
		close(client);
		f.ctrl_fd = -1;
		if (f.db_dirty && !f.broken) {
			f.db_dirty = false;
			(void)fpc_store_db(&f);
		}
		if (f.broken) {
			fprintf(stderr, "fpc1511-worker: TEE session broken, reopening\n");
			fpc_power_off(&f);
			fpc_close_session(&f);
			close(f.tee_fd);
			f.tee_fd = -1;
			f.bio_ready = false;
			f.db_loaded = false;
			f.db_dirty = false;
			f.broken = false;
			f.tee_fd = open(FPC_TEE_DEVICE, O_RDWR | O_CLOEXEC);
			if (f.tee_fd < 0 || fpc_open_session(&f, fw_path) < 0 ||
			    fpc_power_on(&f) || fpc_bio_init(&f) || fpc_load_db(&f)) {
				fprintf(stderr, "fpc1511-worker: reopen failed, exiting\n");
				goto done;
			}
		}
	}
	ret = 0;

done:
	close(listener);
	if (bound) {
		struct stat cur;
		if (!lstat(FPC_SOCKET, &cur) && cur.st_dev == owned.st_dev &&
		    cur.st_ino == owned.st_ino)
			unlink(FPC_SOCKET);
	}
	fpc_power_sleep(&f);
	fpc_close_session(&f);
	fpc_hw_power_off(&f);
	if (f.fp_fd >= 0)
		close(f.fp_fd);
	if (f.tee_fd >= 0)
		close(f.tee_fd);
	return ret;
}

static int resident_connect(void)
{
	struct stat node, self, server;
	if (!runtime_private() || lstat(FPC_SOCKET, &node) || !S_ISSOCK(node.st_mode) ||
	    node.st_uid || (node.st_mode & 077))
		return -1;
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	struct sockaddr_un addr = { .sun_family = AF_UNIX };
	memcpy(addr.sun_path, FPC_SOCKET, sizeof(FPC_SOCKET));
	struct ucred peer;
	socklen_t psz = sizeof(peer);
	char exe[80];
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) ||
	    getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &peer, &psz) ||
	    psz != sizeof(peer) || peer.uid || peer.pid <= 1)
		goto fail;
	snprintf(exe, sizeof(exe), "/proc/%d/exe", peer.pid);
	if (stat("/proc/self/exe", &self) || stat(exe, &server) ||
	    self.st_dev != server.st_dev || self.st_ino != server.st_ino)
		goto fail;
	return fd;
fail:
	close(fd);
	return -1;
}

static int resident_client(int fd, const char *op, const char *id_str, FILE *records)
{
	char req[80];
	int ret = 1;
	int n = snprintf(req, sizeof(req), "UFFC1 %s%s%s\n", op,
			 id_str ? " " : "", id_str ? id_str : "");
	if (n <= 0 || n >= (int)sizeof(req) || resident_write(fd, req, (size_t)n))
		goto done;

	char received[16385] = { 0 };
	size_t total = 0;
	bool cancelled = false;
	bool interactive = !strcmp(op, "verify") || !strcmp(op, "enroll");
	int64_t deadline = INT64_MAX;

	for (;;) {
		if (worker_stopping && !cancelled) {
			shutdown(fd, SHUT_WR);
			cancelled = true;
			deadline = monotonic_ms() + 15000;
		}
		if (monotonic_ms() >= deadline)
			break;
		struct pollfd p[2] = {
			{ .fd = fd, .events = POLLIN },
			{ .fd = cancelled || !interactive ? -1 : STDIN_FILENO, .events = POLLIN },
		};
		int ready = poll(p, 2, 100);
		if (ready < 0 && errno == EINTR)
			continue;
		if (ready < 0 || (p[0].revents & (POLLERR | POLLNVAL)))
			break;
		if (p[0].revents & (POLLIN | POLLHUP)) {
			char buf[1024];
			ssize_t cnt = read(fd, buf, sizeof(buf));
			if (cnt == 0) {
				if (!cancelled && (!strncmp(received, "UFF1 result ", 12) ||
						   strstr(received, "\nUFF1 result ")))
					ret = 0;
				break;
			}
			if (cnt < 0) {
				if (errno == EINTR)
					continue;
				break;
			}
			if ((size_t)cnt > sizeof(received) - 1 - total)
				break;
			memcpy(received + total, buf, (size_t)cnt);
			total += (size_t)cnt;
			if (fwrite(buf, 1, (size_t)cnt, records) != (size_t)cnt ||
			    fflush(records))
				break;
		}
		if (p[1].revents & (POLLIN | POLLHUP)) {
			uint8_t buf[256];
			ssize_t cnt = read(STDIN_FILENO, buf, sizeof(buf));
			if (cnt < 0 && errno == EINTR)
				continue;
			if (cnt <= 0) {
				shutdown(fd, SHUT_WR);
				cancelled = true;
				deadline = monotonic_ms() + 15000;
			} else {
				int failed = resident_write(fd, buf, (size_t)cnt);
				explicit_bzero(buf, sizeof(buf));
				if (failed)
					break;
			}
		}
	}
done:
	shutdown(fd, SHUT_RDWR);
	close(fd);
	return ret;
}

int main(int argc, char **argv)
{
	int argi = 1;
	if (argc > argi && !strncmp(argv[argi], "--project=", 10))
		argi++;
	if (argc - argi < 2) {
		fprintf(stderr, "usage: fpc1511-worker <probe|open|list|delete|enroll|verify|serve> <firmware> [id]\n");
		return 1;
	}
	const char *op = argv[argi];
	const char *fw_path = argv[argi + 1];
	const char *id_arg = (argc - argi >= 3) ? argv[argi + 2] : NULL;

	if (geteuid() != 0 || prctl(PR_SET_DUMPABLE, 0) || !firmware_ok(fw_path))
		return 2;

	struct sigaction sa = { 0 };
	sa.sa_handler = on_signal;
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);

	if (!strcmp(op, "serve"))
		return resident_serve(fw_path);

	int rec_fd = fcntl(STDOUT_FILENO, F_DUPFD_CLOEXEC, 4);
	if (rec_fd < 0 || dup2(STDERR_FILENO, STDOUT_FILENO) < 0)
		return 2;
	FILE *records = fdopen(rec_fd, "w");
	if (!records) {
		close(rec_fd);
		return 2;
	}

	int resident = resident_connect();
	if (resident >= 0) {
		const char *id_str = (!strcmp(op, "delete") && id_arg) ? id_arg : NULL;
		int status = resident_client(resident, op, id_str, records);
		if (fclose(records))
			status = 1;
		return status ? 1 : 0;
	}

	struct fpc_ctx f = {
		.tee_fd = -1,
		.fp_fd = -1,
		.ctrl_fd = STDIN_FILENO,
		.records = records,
	};

	f.tee_fd = open(FPC_TEE_DEVICE, O_RDWR | O_CLOEXEC);
	if (f.tee_fd < 0) {
		fprintf(stderr, "fpc1511-worker: open %s: %s\n", FPC_TEE_DEVICE, strerror(errno));
		fclose(records);
		return 1;
	}

	int rc = fpc_open_session(&f, fw_path);
	if (!rc) {
		uint32_t id = 0;
		if (!strcmp(op, "delete")) {
			if (!id_arg || parse_template_id(id_arg, &id))
				rc = -EINVAL;
		}
		if (!rc)
			rc = fpc_operate(&f, op, id);
	}

	fpc_power_sleep(&f);
	fpc_close_session(&f);
	fpc_hw_power_off(&f);
	if (f.fp_fd >= 0)
		close(f.fp_fd);
	if (f.tee_fd >= 0)
		close(f.tee_fd);
	if (fclose(records))
		rc = -EPIPE;

	return rc ? 1 : 0;
}
