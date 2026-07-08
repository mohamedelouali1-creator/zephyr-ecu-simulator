/*
 * UDS Tester - Host-side tool for testing UDS services over UART
 *
 * Compile: gcc -o uds_tester uds_tester.c
 * Usage:   ./uds_tester <serial_port>
 *
 * Example: ./uds_tester /dev/ttyUSB0
 *
 * Protocol with ECU:
 *   Send:   "UDS <hex bytes>\n"
 *   Receive: "UDS_RSP <hex bytes>\n"
 *   Other lines from ECU (state, DTCs) are displayed as-is.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>
#include <errno.h>
#include <time.h>
#include <ctype.h>
#include <stdint.h>
#include <stdbool.h>
#include <sys/time.h>

/* ---- Configuration ---- */
#define MAX_LINE         512
#define RESPONSE_TIMEOUT 2000  /* ms to wait for UDS_RSP */
#define BAUD_RATE        B115200

/* ---- UDS Constants ---- */
#define UDS_SID_DIAGNOSTIC_SESSION_CONTROL  0x10
#define UDS_SID_ECU_RESET                   0x11
#define UDS_SID_CLEAR_DIAGNOSTIC_INFO       0x14
#define UDS_SID_READ_DTC_INFO               0x19
#define UDS_SID_READ_DATA_BY_IDENTIFIER     0x22
#define UDS_SID_SECURITY_ACCESS             0x27
#define UDS_SID_TESTER_PRESENT              0x3E
#define UDS_SID_WRITE_DATA_BY_IDENTIFIER    0x2E
#define UDS_SID_RESPONSE_BASE               0x40
#define UDS_SID_NEGATIVE_RESPONSE           0x7F

#define UDS_SESSION_DEFAULT                 0x01
#define UDS_SESSION_PROGRAMMING             0x02
#define UDS_SESSION_EXTENDED                0x03

#define DID_ENGINE_RPM     0x2001
#define DID_COOLANT_TEMP   0x2002
#define DID_VEHICLE_SPEED  0x2003
#define DID_DRIVE_MODE     0x2004
#define DID_UDS_SESSION    0x2005
#define DID_SECURITY_STATUS 0x2006

/* ---- NRC names ---- */
static const char *nrc_name(uint8_t nrc)
{
    switch (nrc) {
    case 0x11: return "SNS (ServiceNotSupported)";
    case 0x12: return "SFNS (SubFunctionNotSupported)";
    case 0x13: return "IMLOIF (IncorrectMessageLengthOrInvalidFormat)";
    case 0x22: return "CNC (ConditionsNotCorrect)";
    case 0x31: return "ROOR (RequestOutOfRange)";
    case 0x33: return "SAD (SecurityAccessDenied)";
    case 0x7E: return "SFNSIAS (SubFunctionNotSupportedInActiveSession)";
    default:   return "Unknown NRC";
    }
}

/* ---- DTC code to name ---- */
static const char *dtc_name(uint32_t code)
{
    switch (code) {
    case 0x021900: return "Engine RPM - Signal Invalid";
    case 0x021700: return "Engine Coolant Temp - Signal Invalid";
    default:       return "Unknown DTC";
    }
}

/* ---- Session name ---- */
static const char *session_name(uint8_t s)
{
    switch (s) {
    case 0x01: return "DEFAULT";
    case 0x02: return "PROGRAMMING";
    case 0x03: return "EXTENDED";
    default:   return "UNKNOWN";
    }
}

/* ---- Drive mode name ---- */
static const char *drive_mode_name(uint8_t m)
{
    switch (m) {
    case 0: return "CITY";
    case 1: return "HIGHWAY";
    case 2: return "SPORT";
    default: return "UNKNOWN";
    }
}

/* ---- Serial port with persistent line buffer ---- */
static int serial_fd = -1;

/* Persistent buffer that accumulates received data across calls */
static char accum_buf[4096];
static int  accum_len = 0;

static int serial_open(const char *port)
{
    serial_fd = open(port, O_RDWR | O_NOCTTY);
    if (serial_fd < 0) {
        fprintf(stderr, "ERROR: cannot open %s: %s\n", port, strerror(errno));
        return -1;
    }

    struct termios tty;
    memset(&tty, 0, sizeof(tty));

    if (tcgetattr(serial_fd, &tty) != 0) {
        fprintf(stderr, "ERROR: tcgetattr: %s\n", strerror(errno));
        close(serial_fd);
        return -1;
    }

    cfsetospeed(&tty, BAUD_RATE);
    cfsetispeed(&tty, BAUD_RATE);

    tty.c_cflag &= ~CSIZE;
    tty.c_cflag |= CS8;
    tty.c_cflag &= ~PARENB;
    tty.c_cflag &= ~CSTOPB;
    tty.c_cflag &= ~CRTSCTS;
    tty.c_cflag |= CREAD | CLOCAL;

    tty.c_lflag &= ~(ICANON | ECHO | ECHOE | ECHONL | ISIG);
    tty.c_iflag &= ~(IXON | IXOFF | IXANY | INLCR | IGNCR | ICRNL);
    tty.c_iflag |= IGNBRK;
    tty.c_oflag &= ~OPOST;

    tty.c_cc[VMIN]  = 0;
    tty.c_cc[VTIME] = 2; /* 200ms read timeout */

    if (tcsetattr(serial_fd, TCSANOW, &tty) != 0) {
        fprintf(stderr, "ERROR: tcsetattr: %s\n", strerror(errno));
        close(serial_fd);
        return -1;
    }

    tcflush(serial_fd, TCIOFLUSH);
    return 0;
}

static void serial_close(void)
{
    if (serial_fd >= 0) close(serial_fd);
}

static int serial_write(const char *buf)
{
    int len = strlen(buf);
    int written = write(serial_fd, buf, len);
    if (written != len) {
        fprintf(stderr, "ERROR: serial write failed: %s\n", strerror(errno));
        return -1;
    }
    return 0;
}

/*
 * Read one line from the serial port using a persistent accumulation buffer.
 * Returns a pointer to a static line buffer, or NULL on timeout.
 * Non-UDS_RSP lines are printed as [ECU] log and skipped.
 * If wait_for_uds_rsp is true, only returns when a UDS_RSP line is found
 * (other lines are displayed and discarded).
 * If wait_for_uds_rsp is false, returns any line.
 */
static char *read_serial_line(int timeout_ms, bool wait_for_uds_rsp)
{
    struct timeval start, now;
    gettimeofday(&start, NULL);

    while (1) {
        /* Try to extract a complete line from the accumulation buffer */
        char *nl = memchr(accum_buf, '\n', accum_len);
        if (nl) {
            int len = nl - accum_buf;
            /* Trim trailing \r */
            while (len > 0 && accum_buf[len-1] == '\r') len--;

            static char line[1024];
            int copy_len = len < (int)sizeof(line) - 1 ? len : (int)sizeof(line) - 1;
            memcpy(line, accum_buf, copy_len);
            line[copy_len] = '\0';

            /* Remove consumed data from buffer */
            int remaining = accum_len - (nl - accum_buf + 1);
            if (remaining > 0)
                memmove(accum_buf, nl + 1, remaining);
            accum_len = remaining;

            if (wait_for_uds_rsp) {
                /* Print non-UDS_RSP lines and keep looking */
                if (strncmp(line, "UDS_RSP", 7) != 0) {
                    printf("  [ECU] %s\n", line);
                    continue;
                }
            }
            return line;
        }

        /* No complete line yet — read more data */
        struct timeval diff;
        gettimeofday(&now, NULL);
        timersub(&now, &start, &diff);
        int elapsed = diff.tv_sec * 1000 + diff.tv_usec / 1000;
        if (elapsed >= timeout_ms) return NULL;

        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(serial_fd, &fds);
        int remain = timeout_ms - elapsed;
        struct timeval tv = { remain / 1000, (remain % 1000) * 1000 };

        int ret = select(serial_fd + 1, &fds, NULL, NULL, &tv);
        if (ret <= 0) return NULL;

        int space = (int)sizeof(accum_buf) - accum_len - 1;
        if (space <= 0) {
            /* Buffer full — discard oldest half */
            int half = accum_len / 2;
            memmove(accum_buf, accum_buf + half, accum_len - half);
            accum_len -= half;
            space = (int)sizeof(accum_buf) - accum_len - 1;
        }

        int n = read(serial_fd, accum_buf + accum_len, space);
        if (n > 0) {
            accum_len += n;
            accum_buf[accum_len] = '\0';
        }
    }
}

/* ---- Hex helpers ---- */
static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

static int parse_hex(const char *str, uint8_t *out, int max)
{
    int cnt = 0;
    while (*str) {
        while (*str == ' ') str++;
        if (!*str) break;
        int hi = hex_val(*str++);
        if (hi < 0) return -1;
        int lo = 0;
        if (*str && *str != ' ') { lo = hex_val(*str++); if (lo < 0) return -1; }
        if (cnt >= max) return -1;
        out[cnt++] = (uint8_t)((hi << 4) | lo);
        while (*str == ' ') str++;
    }
    return cnt;
}

/* ---- UDS response state ---- */
typedef struct {
    uint8_t raw[512];
    int     raw_len;
    bool    is_negative;
    uint8_t sid;
    uint8_t nrc;
    uint8_t payload[508];
    int     payload_len;
} uds_rsp_t;

static void parse_uds_response(const uint8_t *data, int len, uds_rsp_t *rsp)
{
    memset(rsp, 0, sizeof(*rsp));
    if (len < 2) return;

    memcpy(rsp->raw, data, len);
    rsp->raw_len = len;

    if (data[0] == UDS_SID_NEGATIVE_RESPONSE) {
        rsp->is_negative = true;
        rsp->sid = data[1];
        rsp->nrc = data[2];
        rsp->payload_len = len - 3;
        if (rsp->payload_len > 0) memcpy(rsp->payload, data + 3, rsp->payload_len);
    } else {
        rsp->is_negative = false;
        rsp->sid = data[0];
        rsp->payload_len = len - 1;
        if (rsp->payload_len > 0) memcpy(rsp->payload, data + 1, rsp->payload_len);
    }
}

static void print_hex(const uint8_t *data, int len)
{
    for (int i = 0; i < len; i++) printf(" %02X", data[i]);
}

static void display_response(uds_rsp_t *rsp)
{
    printf("  Response:");
    print_hex(rsp->raw, rsp->raw_len);
    printf("\n");

    if (rsp->is_negative) {
        printf("  >> NEGATIVE: SID=0x%02X, NRC=0x%02X (%s)\n",
               rsp->sid, rsp->nrc, nrc_name(rsp->nrc));
    } else {
        printf("  >> POSITIVE: SID=0x%02X\n", rsp->sid);
    }
}

/* ---- Send UDS command and wait for response ---- */
static int send_uds_command(const char *hex_cmd, uds_rsp_t *rsp)
{
    char send_buf[MAX_LINE];
    snprintf(send_buf, sizeof(send_buf), "UDS %s\n", hex_cmd);

    if (serial_write(send_buf) < 0) return -1;

    printf("  Sent: UDS %s\n", hex_cmd);

    /* Read lines — read_serial_line with wait_for_uds_rsp=true handles
     * the accumulation, displays non-UDS_RSP lines, and returns only UDS_RSP */
    char *line = read_serial_line(RESPONSE_TIMEOUT, true);
    if (!line) {
        printf("  !! No UDS_RSP received (timeout)\n");
        return -1;
    }

    /* Parse the UDS_RSP <hex> line */
    const char *hex = line + 7;
    while (*hex == ' ') hex++;
    uint8_t rsp_data[512];
    int rsp_len = parse_hex(hex, rsp_data, sizeof(rsp_data));
    if (rsp_len <= 0) {
        printf("  !! Failed to parse UDS_RSP payload\n");
        return -1;
    }

    parse_uds_response(rsp_data, rsp_len, rsp);
    display_response(rsp);
    return 0;
}

/* ---- Interactive Menu ---- */
static int current_session = UDS_SESSION_DEFAULT;
static bool security_unlocked = false;

static void print_header(void)
{
    printf("\n");
    printf("  ╔══════════════════════════════════════════════╗\n");
    printf("  ║          UDS TESTER - ECU Simulator          ║\n");
    printf("  ╠══════════════════════════════════════════════╣\n");
    printf("  ║  Session: 0x%02X (%s)                   ║\n",
           current_session, session_name(current_session));
    printf("  ║  Security: %s                          ║\n",
           security_unlocked ? "UNLOCKED" : "LOCKED");
    printf("  ╠══════════════════════════════════════════════╣\n");
    printf("  ║  1. DiagnosticSessionControl (0x10)         ║\n");
    printf("  ║  2. SecurityAccess (0x27)                   ║\n");
    printf("  ║  3. ReadDataByIdentifier (0x22)             ║\n");
    printf("  ║  4. WriteDataByIdentifier (0x2E)             ║\n");
    printf("  ║  5. ReadDTCInformation (0x19)               ║\n");
    printf("  ║  6. ClearDiagnosticInformation (0x14)        ║\n");
    printf("  ║  7. ECUReset (0x11)                          ║\n");
    printf("  ║  8. TesterPresent (0x3E)                    ║\n");
    printf("  ║  9. Send Raw Hex UDS Command                ║\n");
    printf("  ║  0. Exit                                     ║\n");
    printf("  ╚══════════════════════════════════════════════╝\n");
    printf("  Enter choice: ");
    fflush(stdout);
}

/* Sub-menu: Session Control (0x10) */
static void menu_session_control(void)
{
    printf("\n  --- DiagnosticSessionControl (0x10) ---\n");
    printf("  1. Default (0x01)\n");
    printf("  2. Extended (0x03)\n");
    printf("  3. Programming (0x02)\n");
    printf("  Choice: ");
    fflush(stdout);

    char buf[16];
    if (!fgets(buf, sizeof(buf), stdin)) return;
    int sub = atoi(buf);

    const char *hex = NULL;
    uint8_t session = 0;
    switch (sub) {
    case 1: hex = "10 01"; session = UDS_SESSION_DEFAULT; break;
    case 2: hex = "10 03"; session = UDS_SESSION_EXTENDED; break;
    case 3: hex = "10 02"; session = UDS_SESSION_PROGRAMMING; break;
    default: printf("  Invalid choice.\n"); return;
    }

    uds_rsp_t rsp;
    if (send_uds_command(hex, &rsp) == 0 && !rsp.is_negative) {
        current_session = session;
        security_unlocked = false;
        printf("  >> Session changed to %s\n", session_name(session));
    }
}

/* Sub-menu: Security Access (0x27) */
static void menu_security_access(void)
{
    printf("\n  --- SecurityAccess (0x27) ---\n");

    /* Step 1: Request Seed */
    printf("  Step 1: Requesting seed...\n");
    uds_rsp_t rsp;
    if (send_uds_command("27 01", &rsp) < 0 || rsp.is_negative) {
        printf("  !! Seed request failed\n");
        return;
    }

    /* Parse seed from response: 67 01 <4-byte-seed> */
    if (rsp.payload_len < 5 || rsp.payload[0] != 0x01) {
        printf("  !! Unexpected seed response format\n");
        return;
    }

    uint32_t seed = ((uint32_t)rsp.payload[1] << 24) |
                    ((uint32_t)rsp.payload[2] << 16) |
                    ((uint32_t)rsp.payload[3] << 8)  |
                    rsp.payload[4];
    printf("  >> Seed = 0x%08X\n", seed);

    /* Step 2: Compute key = ~seed */
    uint32_t key = ~seed;
    printf("  Step 2: Computed key = 0x%08X (bitwise NOT of seed)\n", key);

    char key_cmd[64];
    snprintf(key_cmd, sizeof(key_cmd), "27 02 %02X %02X %02X %02X",
             (unsigned)((key >> 24) & 0xFF),
             (unsigned)((key >> 16) & 0xFF),
             (unsigned)((key >> 8) & 0xFF),
             (unsigned)(key & 0xFF));
    printf("  Sending key...\n");

    if (send_uds_command(key_cmd, &rsp) == 0 && !rsp.is_negative) {
        security_unlocked = true;
        printf("  >> Security UNLOCKED! You can now use restricted services.\n");
    } else {
        printf("  !! Security access denied. Verify seed/key algorithm.\n");
    }
}

/* Sub-menu: ReadDataByIdentifier (0x22) */
static void menu_read_data(void)
{
    printf("\n  --- ReadDataByIdentifier (0x22) ---\n");
    printf("  1. Engine RPM         (DID 0x2001)\n");
    printf("  2. Coolant Temp       (DID 0x2002)\n");
    printf("  3. Vehicle Speed      (DID 0x2003)\n");
    printf("  4. Drive Mode         (DID 0x2004)\n");
    printf("  5. UDS Session        (DID 0x2005)\n");
    printf("  6. Security Status    (DID 0x2006)\n");
    printf("  Choice: ");
    fflush(stdout);

    char buf[16];
    if (!fgets(buf, sizeof(buf), stdin)) return;
    int sub = atoi(buf);

    const char *hex = NULL;
    uint16_t did = 0;
    const char *desc = NULL;
    switch (sub) {
    case 1: hex = "22 20 01"; did = DID_ENGINE_RPM;    desc = "Engine RPM"; break;
    case 2: hex = "22 20 02"; did = DID_COOLANT_TEMP;  desc = "Coolant Temp"; break;
    case 3: hex = "22 20 03"; did = DID_VEHICLE_SPEED; desc = "Vehicle Speed"; break;
    case 4: hex = "22 20 04"; did = DID_DRIVE_MODE;    desc = "Drive Mode"; break;
    case 5: hex = "22 20 05"; did = DID_UDS_SESSION;   desc = "UDS Session"; break;
    case 6: hex = "22 20 06"; did = DID_SECURITY_STATUS; desc = "Security Status"; break;
    default: printf("  Invalid choice.\n"); return;
    }

    uds_rsp_t rsp;
    if (send_uds_command(hex, &rsp) < 0) return;
    if (rsp.is_negative) return;

    /* Response: 62 <DID2> <data...> */
    /* payload[0..1] = DID, payload[2+] = data */
    if (rsp.payload_len < 4) { printf("  !! Short response\n"); return; }

    uint16_t rsp_did = ((uint16_t)rsp.payload[0] << 8) | rsp.payload[1];
    if (rsp_did != did) { printf("  !! DID mismatch\n"); return; }

    printf("  >> %s = ", desc);
    switch (did) {
    case DID_ENGINE_RPM: {
        uint16_t val = ((uint16_t)rsp.payload[2] << 8) | rsp.payload[3];
        printf("%u RPM\n", val);
        break;
    }
    case DID_COOLANT_TEMP: {
        uint32_t raw = ((uint32_t)rsp.payload[2] << 24) |
                       ((uint32_t)rsp.payload[3] << 16) |
                       ((uint32_t)rsp.payload[4] << 8)  |
                       rsp.payload[5];
        float temp;
        memcpy(&temp, &raw, sizeof(temp));
        printf("%.1f C\n", temp);
        break;
    }
    case DID_VEHICLE_SPEED: {
        uint32_t raw = ((uint32_t)rsp.payload[2] << 24) |
                       ((uint32_t)rsp.payload[3] << 16) |
                       ((uint32_t)rsp.payload[4] << 8)  |
                       rsp.payload[5];
        float speed;
        memcpy(&speed, &raw, sizeof(speed));
        printf("%.1f km/h\n", speed);
        break;
    }
    case DID_DRIVE_MODE:
        printf("%s (0x%02X)\n", drive_mode_name(rsp.payload[2]), rsp.payload[2]);
        break;
    case DID_UDS_SESSION:
        printf("0x%02X (%s)\n", rsp.payload[2], session_name(rsp.payload[2]));
        break;
    case DID_SECURITY_STATUS:
        printf("%s\n", rsp.payload[2] ? "UNLOCKED" : "LOCKED");
        break;
    default:
        print_hex(rsp.payload + 2, rsp.payload_len - 2);
        printf("\n");
        break;
    }
}

/* Sub-menu: WriteDataByIdentifier (0x2E) */
static void menu_write_data(void)
{
    printf("\n  --- WriteDataByIdentifier (0x2E) ---\n");
    printf("  1. Drive Mode    (DID 0x2004) - 0=CITY 1=HIGHWAY 2=SPORT\n");
    printf("  2. UDS Session   (DID 0x2005) - 0x01/0x02/0x03\n");
    printf("  3. Security Status (DID 0x2006) - 0=LOCK 1=UNLOCK\n");
    printf("  Choice: ");
    fflush(stdout);

    char buf[64];
    if (!fgets(buf, sizeof(buf), stdin)) return;
    int sub = atoi(buf);

    printf("  Enter value (hex or decimal): ");
    fflush(stdout);
    if (!fgets(buf, sizeof(buf), stdin)) return;
    int val = (int)strtol(buf, NULL, 0);

    char hex[64];
    switch (sub) {
    case 1:
        if (val < 0 || val > 2) { printf("  Invalid drive mode (0-2).\n"); return; }
        snprintf(hex, sizeof(hex), "2E 20 04 %02X", val);
        break;
    case 2:
        snprintf(hex, sizeof(hex), "2E 20 05 %02X", val & 0xFF);
        break;
    case 3:
        snprintf(hex, sizeof(hex), "2E 20 06 %02X", val ? 1 : 0);
        break;
    default:
        printf("  Invalid choice.\n");
        return;
    }

    uds_rsp_t rsp;
    if (send_uds_command(hex, &rsp) == 0 && !rsp.is_negative) {
        printf("  >> Write successful. ");
        if (sub == 2) current_session = val & 0xFF;
        if (sub == 3) security_unlocked = (val != 0);
        printf("(local state updated)\n");
    }
}

/* Sub-menu: ReadDTCInformation (0x19) */
static void menu_dtc_info(void)
{
    printf("\n  --- ReadDTCInformation (0x19) ---\n");
    printf("  1. Report Number of DTC by Status Mask\n");
    printf("  2. Report DTC by Status Mask\n");
    printf("  3. Report Snapshot Record by DTC\n");
    printf("  Choice: ");
    fflush(stdout);

    char buf[64];
    if (!fgets(buf, sizeof(buf), stdin)) return;
    int sub = atoi(buf);

    switch (sub) {
    case 1: {
        printf("  Enter status mask (hex, e.g. 0x2F for all): ");
        fflush(stdout);
        if (!fgets(buf, sizeof(buf), stdin)) return;
        int mask = (int)strtol(buf, NULL, 0);
        char hex[32];
        snprintf(hex, sizeof(hex), "19 01 %02X", mask & 0xFF);
        uds_rsp_t rsp;
        if (send_uds_command(hex, &rsp) == 0 && !rsp.is_negative && rsp.payload_len >= 4) {
            printf("  >> DTC count with mask 0x%02X: %u\n", mask, rsp.payload[3]);
        }
        break;
    }
    case 2: {
        printf("  Enter status mask (hex, e.g. 0x2F): ");
        fflush(stdout);
        if (!fgets(buf, sizeof(buf), stdin)) return;
        int mask = (int)strtol(buf, NULL, 0);
        char hex[32];
        snprintf(hex, sizeof(hex), "19 02 %02X", mask & 0xFF);
        uds_rsp_t rsp;
        if (send_uds_command(hex, &rsp) == 0 && !rsp.is_negative && rsp.payload_len >= 4) {
            int count = rsp.payload[3];
            printf("  >> %u DTC(s) found:\n", count);
            /* Each entry: 3 bytes DTC + 1 byte status */
            int offset = 4;
            for (int i = 0; i < count; i++) {
                if (offset + 4 > rsp.payload_len) break;
                uint32_t code = ((uint32_t)rsp.payload[offset] << 16) |
                                ((uint32_t)rsp.payload[offset+1] << 8) |
                                rsp.payload[offset+2];
                uint8_t st = rsp.payload[offset+3];
                printf("     %06X [0x%02X] %s\n", code, st, dtc_name(code));
                offset += 4;
            }
        }
        break;
    }
    case 3: {
        printf("  Enter DTC code (hex, 6 digits e.g. 021900): ");
        fflush(stdout);
        if (!fgets(buf, sizeof(buf), stdin)) return;
        unsigned int dtc = (unsigned int)strtoul(buf, NULL, 16);
        char hex[32];
        snprintf(hex, sizeof(hex), "19 04 %02X %02X %02X 01",
                 (unsigned)((dtc >> 16) & 0xFF),
                 (unsigned)((dtc >> 8) & 0xFF),
                 (unsigned)(dtc & 0xFF));
        uds_rsp_t rsp;
        if (send_uds_command(hex, &rsp) == 0 && !rsp.is_negative) {
            /* Response: 59 <DTC3> <record> <status> <data...> */
            if (rsp.payload_len >= 7) {
                uint32_t rsp_dtc = ((uint32_t)rsp.payload[0] << 16) |
                                   ((uint32_t)rsp.payload[1] << 8) |
                                   rsp.payload[2];
                uint8_t rec = rsp.payload[3];
                uint8_t st  = rsp.payload[4];
                uint16_t ff_rpm = ((uint16_t)rsp.payload[5] << 8) | rsp.payload[6];
                int16_t ff_temp_d = 0;
                uint16_t ff_speed_d = 0;
                if (rsp.payload_len >= 9) {
                    ff_temp_d = ((int16_t)rsp.payload[7] << 8) | rsp.payload[8];
                }
                if (rsp.payload_len >= 11) {
                    ff_speed_d = ((uint16_t)rsp.payload[9] << 8) | rsp.payload[10];
                }
                printf("  >> DTC %06X | Status:0x%02X | Record:%u\n", rsp_dtc, st, rec);
                printf("     Freeze Frame: RPM=%u", ff_rpm);
                if (rsp.payload_len >= 9) printf(" Temp=%.1fC", ff_temp_d / 10.0f);
                if (rsp.payload_len >= 11) printf(" Speed=%.1f km/h", ff_speed_d / 10.0f);
                printf("\n");
            }
        }
        break;
    }
    default:
        printf("  Invalid choice.\n");
        break;
    }
}

/* ClearDiagnosticInformation (0x14) */
static void menu_clear_dtc(void)
{
    printf("\n  --- ClearDiagnosticInformation (0x14) ---\n");
    printf("  Clearing all DTCs (group 0xFFFFFF)...\n");
    uds_rsp_t rsp;
    if (send_uds_command("14 FF FF FF", &rsp) == 0 && !rsp.is_negative) {
        printf("  >> All DTCs cleared!\n");
    }
}

/* ECUReset (0x11) */
static void menu_ecu_reset(void)
{
    printf("\n  --- ECUReset (0x11) ---\n");
    printf("  1. Hard Reset (0x01)\n");
    printf("  2. Key Off/On Reset (0x02)\n");
    printf("  Choice: ");
    fflush(stdout);

    char buf[16];
    if (!fgets(buf, sizeof(buf), stdin)) return;
    int sub = atoi(buf);

    const char *hex = NULL;
    switch (sub) {
    case 1: hex = "11 01"; break;
    case 2: hex = "11 02"; break;
    default: printf("  Invalid.\n"); return;
    }

    uds_rsp_t rsp;
    if (send_uds_command(hex, &rsp) == 0 && !rsp.is_negative) {
        printf("  >> ECU reset command sent successfully.\n");
        printf("  !! NOTE: The ECU may reboot. Reconnect if needed.\n");
        current_session = UDS_SESSION_DEFAULT;
        security_unlocked = false;
    }
}

/* TesterPresent (0x3E) */
static void menu_tester_present(void)
{
    printf("\n  --- TesterPresent (0x3E) ---\n");
    uds_rsp_t rsp;
    if (send_uds_command("3E 00", &rsp) == 0 && !rsp.is_negative) {
        printf("  >> TesterPresent OK. S3 timer reset on ECU.\n");
    }
}

/* Raw hex command */
static void menu_raw_hex(void)
{
    printf("\n  --- Send Raw Hex Command ---\n");
    printf("  Enter hex bytes (e.g. 10 03): ");
    fflush(stdout);

    char buf[MAX_LINE];
    if (!fgets(buf, sizeof(buf), stdin)) return;

    size_t len = strlen(buf);
    while (len > 0 && (buf[len-1] == '\n' || buf[len-1] == '\r')) buf[--len] = '\0';

    if (len == 0) return;

    uint8_t test[256];
    int n = parse_hex(buf, test, sizeof(test));
    if (n <= 0) { printf("  Invalid hex.\n"); return; }

    uds_rsp_t rsp;
    send_uds_command(buf, &rsp);

    /* Update local session/security tracking if the raw command affected them */
    if (!rsp.is_negative && n >= 1) {
        if (test[0] == UDS_SID_DIAGNOSTIC_SESSION_CONTROL && n >= 2) {
            current_session = test[1] & 0x7F;
            security_unlocked = false;
        }
    }
}

/* ---- Help text ---- */
static void print_workflow_help(void)
{
    printf("\n");
    printf("  ===== TYPICAL TEST WORKFLOW =====\n");
    printf("\n");
    printf("  Step 1: Session Control (menu 1)\n");
    printf("     Switch to Extended (0x03) or Programming (0x02) session\n");
    printf("     Only DEFAULT session is active at boot\n");
    printf("\n");
    printf("  Step 2: Security Access (menu 2)\n");
    printf("     Request seed -> ECU sends random seed\n");
    printf("     Send key = bitwise NOT of seed -> Security UNLOCKED\n");
    printf("     Required for: ECUReset, ClearDTC, WriteData\n");
    printf("\n");
    printf("  Step 3: Test services\n");
    printf("     - ReadData (0x22): works in DEFAULT + EXTENDED\n");
    printf("     - ReadDTC  (0x19): works in DEFAULT + EXTENDED\n");
    printf("     - WriteData (0x2E): needs EXTENDED + security\n");
    printf("     - ClearDTC (0x14): needs EXTENDED + security\n");
    printf("     - ECUReset (0x11): needs EXTENDED + security\n");
    printf("\n");
    printf("  S3 Timeout: ECU returns to DEFAULT session after 5s\n");
    printf("     of inactivity. Send TesterPresent (menu 8) to keep session.\n");
    printf("\n");
    printf("  Fault Injection: Use physical buttons on ECU to trigger\n");
    printf("     DTCs (RPM fault -> 0x021900, Temp fault -> 0x021700)\n");
    printf("  =================================\n");
}

/* ---- Main ---- */
int main(int argc, char **argv)
{
    const char *port = NULL;

    if (argc < 2) {
        fprintf(stderr, "Usage: %s <serial_port>\n", argv[0]);
        fprintf(stderr, "Example: %s /dev/ttyUSB0\n", argv[0]);
        return 1;
    }
    port = argv[1];

    if (serial_open(port) < 0) return 1;

    /* Drain any initial boot chatter */
    usleep(500000);
    tcflush(serial_fd, TCIOFLUSH);

    printf("  Connected to %s at 115200 baud.\n", port);
    printf("  Press Ctrl+C to exit.\n");

    print_workflow_help();

    char choice_buf[16];
    while (1) {
        print_header();
        if (!fgets(choice_buf, sizeof(choice_buf), stdin)) break;
        int choice = atoi(choice_buf);

        switch (choice) {
        case 1: menu_session_control(); break;
        case 2: menu_security_access(); break;
        case 3: menu_read_data(); break;
        case 4: menu_write_data(); break;
        case 5: menu_dtc_info(); break;
        case 6: menu_clear_dtc(); break;
        case 7: menu_ecu_reset(); break;
        case 8: menu_tester_present(); break;
        case 9: menu_raw_hex(); break;
        case 0:
            printf("  Goodbye.\n");
            serial_close();
            return 0;
        default:
            printf("  Invalid choice. Try again.\n");
            break;
        }

        printf("\n  Press ENTER to continue...");
        fflush(stdout);
        {
            char tmp[64];
            fgets(tmp, sizeof(tmp), stdin);
        }
    }

    serial_close();
    return 0;
}
