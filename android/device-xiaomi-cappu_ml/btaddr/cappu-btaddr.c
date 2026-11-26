/*
 * cappu-btaddr: give the Bluetooth core of the Mi Pad 3's BCM4356 the tablet's own address.
 *
 * The controller comes out of the patch RAM download with the default address that is
 * written in the .hcd file, the same on every tablet. The kernel (hci_bcm/btbcm) takes
 * that address for a valid one, and the Bluetooth HAL in use binds hci0's HCI user
 * channel and passes packets through without looking at them, so nobody sets the real
 * address. This does, once per boot: Broadcom's "Write BD_ADDR" (opcode 0xfc01) through
 * the same user channel, before the Bluetooth stack opens it. The controller keeps the
 * address until BT_REG_ON goes low, which with hci_bcm on a serdev node is never while
 * the system is up.
 *
 * usage: cappu-btaddr FILE [HCI-INDEX]
 *   FILE: at least six bytes, the address in the order it is written (first byte is the
 *   most significant), as in the MTK NVRAM item APCFG/APRDEB/BT_Addr on nvdata.
 *
 * The address itself is never logged.
 */
#define LOG_TAG "cappu-btaddr"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <log/log.h>

/* from the kernel's include/net/bluetooth/{bluetooth,hci_sock}.h, which are not UAPI */
#define BTPROTO_HCI 1
#define HCI_CHANNEL_USER 1
struct sockaddr_hci {
    sa_family_t hci_family;
    unsigned short hci_dev;
    unsigned short hci_channel;
};

#define H4_COMMAND 0x01
#define H4_EVENT 0x04
#define EVT_CMD_COMPLETE 0x0e
#define EVT_CMD_STATUS 0x0f
#define OP_RESET 0x0c03
#define OP_READ_BD_ADDR 0x1009
#define OP_BCM_WRITE_BD_ADDR 0xfc01

/* hci0 is not there, or still in the kernel's setup (patch RAM at 115200 takes seconds) */
#define OPEN_WAIT_MS 20000
#define CMD_TIMEOUT_MS 2000

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* The address as written, first byte the most significant. */
static int read_address(const char* path, uint8_t addr[6]) {
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        ALOGW("%s: %s; the controller keeps its default address", path, strerror(errno));
        return -1;
    }
    ssize_t n = read(fd, addr, 6);
    close(fd);
    if (n != 6) {
        ALOGW("%s: short file", path);
        return -1;
    }
    static const uint8_t zero[6], ones[6] = {0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
    if (!memcmp(addr, zero, 6) || !memcmp(addr, ones, 6) || (addr[0] & 0x01)) {
        ALOGW("%s: not a device address (empty, or a group address)", path);
        return -1;
    }
    return 0;
}

static int open_user_channel(unsigned short dev) {
    int64_t deadline = now_ms() + OPEN_WAIT_MS;
    int last = 0;

    for (;;) {
        int fd = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, BTPROTO_HCI);
        if (fd < 0) {
            ALOGE("no HCI socket: %s (kernel without CONFIG_BT?)", strerror(errno));
            return -1;
        }
        struct sockaddr_hci sa = {
                .hci_family = AF_BLUETOOTH,
                .hci_dev = dev,
                .hci_channel = HCI_CHANNEL_USER,
        };
        if (!bind(fd, (struct sockaddr*)&sa, sizeof(sa))) return fd;
        int e = errno;
        close(fd);
        /*
         * ENODEV: not registered (yet). EBUSY: the kernel's setup or its first
         * power-on is still running. Anything else will not get better by waiting:
         * EUSERS is the Bluetooth HAL holding the channel, ERFKILL a blocked switch.
         */
        if ((e != ENODEV && e != EBUSY) || now_ms() >= deadline) {
            ALOGE("hci%u user channel: %s%s", dev, strerror(e),
                  e == EBUSY ? " (the kernel's setup of the controller did not finish)" : "");
            return -1;
        }
        if (e != last) ALOGI("hci%u user channel: %s, waiting", dev, strerror(e));
        last = e;
        usleep(250 * 1000);
    }
}

/*
 * Send one command and wait for its Command Complete. Returns the status byte, or -1.
 * ret, if not NULL, gets up to ret_len bytes of return parameters after the status.
 */
static int command(int fd, uint16_t opcode, const uint8_t* par, uint8_t par_len, uint8_t* ret,
                   size_t ret_len) {
    uint8_t pkt[4 + 255];
    pkt[0] = H4_COMMAND;
    pkt[1] = opcode & 0xff;
    pkt[2] = opcode >> 8;
    pkt[3] = par_len;
    if (par_len) memcpy(pkt + 4, par, par_len);
    /* one write per packet: the socket takes whole packets only */
    if (write(fd, pkt, 4 + par_len) != 4 + par_len) {
        ALOGE("command %04x: write: %s", opcode, strerror(errno));
        return -1;
    }

    int64_t deadline = now_ms() + CMD_TIMEOUT_MS;
    for (;;) {
        int64_t left = deadline - now_ms();
        if (left <= 0) {
            ALOGE("command %04x: no answer in %d ms", opcode, CMD_TIMEOUT_MS);
            return -1;
        }
        struct pollfd p = {.fd = fd, .events = POLLIN};
        int r = poll(&p, 1, (int)left);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) {
            ALOGE("command %04x: poll: %s", opcode, strerror(errno));
            return -1;
        }
        if (r == 0) continue;

        uint8_t ev[1 + 2 + 255];
        ssize_t n = read(fd, ev, sizeof(ev));
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            ALOGE("command %04x: read: %s", opcode, strerror(errno));
            return -1;
        }
        if (n < 3 || ev[0] != H4_EVENT) continue;
        /* Command Complete: type, code, length, num packets, opcode (2), status, ... */
        if (ev[1] == EVT_CMD_COMPLETE && n >= 7 && (ev[4] | ev[5] << 8) == opcode) {
            if (ret && ret_len) {
                size_t have = (size_t)n - 7;
                if (have < ret_len) {
                    ALOGE("command %04x: short answer", opcode);
                    return -1;
                }
                memcpy(ret, ev + 7, ret_len);
            }
            return ev[6];
        }
        /* Command Status: type, code, length, status, num packets, opcode (2) */
        if (ev[1] == EVT_CMD_STATUS && n >= 7 && (ev[5] | ev[6] << 8) == opcode && ev[3]) {
            return ev[3];
        }
        /* anything else is not for us */
    }
}

/* 0: the controller reports want (little-endian, as on the wire); 1: another; -1: error */
static int address_is(int fd, const uint8_t want[6]) {
    uint8_t got[6];
    int st = command(fd, OP_READ_BD_ADDR, NULL, 0, got, sizeof(got));
    if (st != 0) {
        if (st > 0) ALOGE("Read BD_ADDR: status 0x%02x", st);
        return -1;
    }
    return memcmp(got, want, 6) ? 1 : 0;
}

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) {
        ALOGE("usage: cappu-btaddr FILE [HCI-INDEX]");
        return 2;
    }
    uint8_t addr[6], wire[6];
    if (read_address(argv[1], addr)) return 0; /* nothing to set is not a failure */
    for (int i = 0; i < 6; i++) wire[i] = addr[5 - i];

    int fd = open_user_channel(argc == 3 ? (unsigned short)atoi(argv[2]) : 0);
    if (fd < 0) return 1;

    int rc = 1, st;
    int is = address_is(fd, wire);
    if (is == 0) {
        ALOGI("the controller already has the address of %s", argv[1]);
        rc = 0;
        goto out;
    }
    if (is < 0) goto out;

    st = command(fd, OP_BCM_WRITE_BD_ADDR, wire, sizeof(wire), NULL, 0);
    if (st != 0) {
        if (st > 0) ALOGE("Write BD_ADDR (0xfc01): status 0x%02x", st);
        goto out;
    }
    is = address_is(fd, wire);
    if (is == 1) {
        /* a controller that only shows the new address after a reset */
        st = command(fd, OP_RESET, NULL, 0, NULL, 0);
        if (st != 0) {
            if (st > 0) ALOGE("Reset: status 0x%02x", st);
            goto out;
        }
        is = address_is(fd, wire);
    }
    if (is == 0) {
        ALOGI("address of %s written to the controller", argv[1]);
        rc = 0;
    } else if (is == 1) {
        ALOGE("the controller accepted Write BD_ADDR but still reports another address");
    }
out:
    close(fd);
    return rc;
}
