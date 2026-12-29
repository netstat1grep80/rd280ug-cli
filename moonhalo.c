#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <errno.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

typedef CFTypeRef IOAVServiceRef;

extern IOAVServiceRef IOAVServiceCreateWithService(CFAllocatorRef allocator, io_service_t service);
extern IOReturn IOAVServiceReadI2C(IOAVServiceRef service, uint32_t chipAddress, uint32_t offset, void *outputBuffer, uint32_t outputBufferSize);
extern IOReturn IOAVServiceWriteI2C(IOAVServiceRef service, uint32_t chipAddress, uint32_t dataAddress, void *inputBuffer, uint32_t inputBufferSize);

enum {
    EDID_LENGTH = 128,
    MAX_DISPLAYS = 8,
    DDC_CHIP_DEFAULT = 0x37,
    DDC_CHIP_MCDP = 0xB7,
    DDC_DATA_ADDR = 0x51,
    VCP_MOONHALO = 0xD7,
    VCP_COLOR_MODE = 0xDC,
    MH_OFF = 0x10,
    MH_ON = 0x20,
    MH_AUTO = 0x30,
    MH_MODE_270 = 0x0100,
    MH_MODE_360 = 0x0200,
    THEME_DARK = 0x30,
    THEME_LIGHT = 0x31,
    TARGET_MODEL = 0x80C3
};

typedef struct {
    io_service_t proxy;
    IOAVServiceRef service;
    uint32_t chip;
    char name[16];
    uint32_t model;
} Display;

static int edid_valid(const unsigned char *edid) {
    static const unsigned char header[8] = {0x00, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00};
    unsigned char sum = 0;
    int i;
    if (memcmp(edid, header, 8) != 0) {
        return 0;
    }
    for (i = 0; i < EDID_LENGTH; i++) {
        sum = (unsigned char)(sum + edid[i]);
    }
    return sum == 0;
}

static void edid_product_name(const unsigned char *edid, char *out, size_t out_len) {
    int d;
    int k;
    size_t n;
    out[0] = '\0';
    if (out_len == 0) {
        return;
    }
    for (d = 54; d <= 108; d += 18) {
        if (edid[d] != 0 || edid[d + 1] != 0 || edid[d + 2] != 0 || edid[d + 3] != 0xFC) {
            continue;
        }
        n = 0;
        for (k = 5; k < 18 && edid[d + k] != 0x0a && n + 1 < out_len; k++) {
            unsigned char ch = edid[d + k];
            if (ch < 0x20 || ch > 0x7e) {
                continue;
            }
            out[n++] = (char)ch;
        }
        while (n > 0 && out[n - 1] == ' ') {
            n--;
        }
        out[n] = '\0';
        return;
    }
}

static int proxy_is_external(io_service_t proxy) {
    CFTypeRef location = IORegistryEntryCreateCFProperty(proxy, CFSTR("Location"), kCFAllocatorDefault, 0);
    int external = location != NULL &&
        CFGetTypeID(location) == CFStringGetTypeID() &&
        CFStringCompare(CFSTR("External"), location, 0) == kCFCompareEqualTo;
    if (location != NULL) {
        CFRelease(location);
    }
    return external;
}

static uint32_t proxy_chip_address(io_service_t proxy) {
    io_registry_entry_t parent = MACH_PORT_NULL;
    uint32_t chip = DDC_CHIP_DEFAULT;
    if (IORegistryEntryGetParentEntry(proxy, kIOServicePlane, &parent) != KERN_SUCCESS) {
        return chip;
    }
    CFTypeRef provider = IORegistryEntryCreateCFProperty(parent, CFSTR("EPICProviderClass"), kCFAllocatorDefault, 0);
    if (provider != NULL && CFGetTypeID(provider) == CFStringGetTypeID() &&
        CFStringCompare(provider, CFSTR("AppleDCPMCDP29XX"), 0) == kCFCompareEqualTo) {
        chip = DDC_CHIP_MCDP;
    }
    if (provider != NULL) {
        CFRelease(provider);
    }
    IOObjectRelease(parent);
    return chip;
}

static int ddc_write_raw(IOAVServiceRef service, uint32_t chip, unsigned char *packet, uint32_t size) {
    IOReturn ret = kIOReturnError;
    int i;
    for (i = 0; i < 2; i++) {
        usleep(10000);
        ret = IOAVServiceWriteI2C(service, chip, DDC_DATA_ADDR, packet, size);
        if (ret != kIOReturnSuccess) {
            return 0;
        }
    }
    return 1;
}

static int ddc_read_vcp(Display *display, unsigned char vcp, uint16_t *current) {
    unsigned char req[4];
    unsigned char reply[12];
    unsigned char checksum;
    int attempt;
    req[0] = 0x82;
    req[1] = 0x01;
    req[2] = vcp;
    req[3] = (unsigned char)(0x6E ^ DDC_DATA_ADDR ^ req[0] ^ req[1] ^ req[2]);
    for (attempt = 0; attempt < 4; attempt++) {
        if (!ddc_write_raw(display->service, display->chip, req, 4)) {
            usleep(50000);
            continue;
        }
        usleep(50000);
        memset(reply, 0, sizeof(reply));
        if (IOAVServiceReadI2C(display->service, display->chip, DDC_DATA_ADDR, reply, 12) != kIOReturnSuccess) {
            usleep(50000);
            continue;
        }
        if (reply[0] != 0x6E || (reply[1] != 0x88 && reply[1] != DDC_DATA_ADDR) || reply[2] != 0x02 || reply[4] != vcp) {
            usleep(50000);
            continue;
        }
        checksum = (unsigned char)(0x50 ^ 0x6E ^ 0x88);
        checksum ^= reply[2];
        checksum ^= reply[3];
        checksum ^= reply[4];
        checksum ^= reply[5];
        checksum ^= reply[6];
        checksum ^= reply[7];
        checksum ^= reply[8];
        checksum ^= reply[9];
        if (checksum != reply[10]) {
            usleep(50000);
            continue;
        }
        if (reply[3] != 0x00) {
            return 0;
        }
        *current = (uint16_t)(((uint16_t)reply[8] << 8) | reply[9]);
        return 1;
    }
    return 0;
}

static int ddc_write_vcp(Display *display, unsigned char vcp, uint16_t value) {
    unsigned char packet[6];
    packet[0] = 0x84;
    packet[1] = 0x03;
    packet[2] = vcp;
    packet[3] = (unsigned char)(value >> 8);
    packet[4] = (unsigned char)(value & 0xff);
    packet[5] = (unsigned char)(0x6E ^ DDC_DATA_ADDR ^ packet[0] ^ packet[1] ^ packet[2] ^ packet[3] ^ packet[4]);
    return ddc_write_raw(display->service, display->chip, packet, 6);
}

static int is_known_switch(uint16_t value) {
    uint16_t sw = (uint16_t)(value & 0x00ff);
    return sw == MH_OFF || sw == MH_ON || sw == MH_AUTO;
}

static int is_known_mode(uint16_t value) {
    uint16_t mode = (uint16_t)(value & 0xff00);
    return mode == MH_MODE_270 || mode == MH_MODE_360;
}

static const char *switch_name(uint16_t value) {
    switch (value & 0x00ff) {
        case MH_OFF:
            return "off";
        case MH_ON:
            return "on";
        case MH_AUTO:
            return "auto";
        default:
            return "unknown";
    }
}

static int executable_dir(char *out, size_t out_len) {
    char raw[PATH_MAX];
    char resolved[PATH_MAX];
    uint32_t size = sizeof(raw);
    char *slash;
    if (_NSGetExecutablePath(raw, &size) != 0) {
        return 0;
    }
    if (realpath(raw, resolved) == NULL) {
        return 0;
    }
    slash = strrchr(resolved, '/');
    if (slash == NULL) {
        return 0;
    }
    if (slash == resolved) {
        if (out_len < 2) {
            return 0;
        }
        out[0] = '/';
        out[1] = '\0';
        return 1;
    }
    *slash = '\0';
    if (strlen(resolved) + 1 > out_len) {
        return 0;
    }
    memcpy(out, resolved, strlen(resolved) + 1);
    return 1;
}

static int state_path(char *out, size_t out_len) {
    char dir[PATH_MAX];
    int n;
    if (!executable_dir(dir, sizeof(dir))) {
        return 0;
    }
    n = snprintf(out, out_len, "%s/.moonhalo.state", dir);
    return n > 0 && (size_t)n < out_len;
}

static int load_state(uint16_t *value) {
    char path[PATH_MAX];
    FILE *fp;
    unsigned int stored = 0;
    if (!state_path(path, sizeof(path))) {
        return 0;
    }
    fp = fopen(path, "r");
    if (fp == NULL) {
        return 0;
    }
    if (fscanf(fp, "%x", &stored) != 1) {
        fclose(fp);
        return 0;
    }
    fclose(fp);
    if (stored > 0xffff) {
        return 0;
    }
    if (!is_known_switch((uint16_t)stored) || !is_known_mode((uint16_t)stored)) {
        return 0;
    }
    *value = (uint16_t)stored;
    return 1;
}

static int save_state(uint16_t value) {
    char path[PATH_MAX];
    char tmp[PATH_MAX];
    FILE *fp;
    int n;
    int fd;
    if (!is_known_switch(value) || !is_known_mode(value)) {
        return 0;
    }
    if (!state_path(path, sizeof(path))) {
        return 0;
    }
    n = snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    if (n < 0 || (size_t)n >= sizeof(tmp)) {
        return 0;
    }
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) {
        return 0;
    }
    fp = fdopen(fd, "w");
    if (fp == NULL) {
        close(fd);
        unlink(tmp);
        return 0;
    }
    if (fprintf(fp, "%04x\n", value) < 0) {
        fclose(fp);
        unlink(tmp);
        return 0;
    }
    if (fclose(fp) != 0) {
        unlink(tmp);
        return 0;
    }
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return 0;
    }
    return 1;
}

static int lock_state(int *fd_out) {
    char path[PATH_MAX];
    char lock_path[PATH_MAX];
    int fd;
    int n;
    if (!state_path(path, sizeof(path))) {
        return 0;
    }
    n = snprintf(lock_path, sizeof(lock_path), "%s.lock", path);
    if (n < 0 || (size_t)n >= sizeof(lock_path)) {
        return 0;
    }
    fd = open(lock_path, O_RDWR | O_CREAT, 0600);
    if (fd < 0) {
        return 0;
    }
    if (flock(fd, LOCK_EX) != 0) {
        close(fd);
        return 0;
    }
    *fd_out = fd;
    return 1;
}

static void unlock_state(int fd) {
    if (fd >= 0) {
        flock(fd, LOCK_UN);
        close(fd);
    }
}

static void release_display(Display *display) {
    if (display->service != NULL) {
        CFRelease(display->service);
        display->service = NULL;
    }
    if (display->proxy != MACH_PORT_NULL) {
        IOObjectRelease(display->proxy);
        display->proxy = MACH_PORT_NULL;
    }
}

static int find_rd280ug(Display *out) {
    io_iterator_t iter = MACH_PORT_NULL;
    io_service_t proxy;
    int found = 0;
    memset(out, 0, sizeof(*out));
    out->proxy = MACH_PORT_NULL;
    if (IOServiceGetMatchingServices(kIOMainPortDefault, IOServiceMatching("DCPAVServiceProxy"), &iter) != KERN_SUCCESS) {
        return 0;
    }
    while ((proxy = IOIteratorNext(iter)) != MACH_PORT_NULL) {
        IOAVServiceRef service;
        unsigned char edid[EDID_LENGTH];
        char name[16];
        uint32_t model;
        if (!proxy_is_external(proxy)) {
            IOObjectRelease(proxy);
            continue;
        }
        service = IOAVServiceCreateWithService(kCFAllocatorDefault, proxy);
        if (service == NULL) {
            IOObjectRelease(proxy);
            continue;
        }
        memset(edid, 0, sizeof(edid));
        if (IOAVServiceReadI2C(service, 0x50, 0x00, edid, EDID_LENGTH) != kIOReturnSuccess || !edid_valid(edid)) {
            CFRelease(service);
            IOObjectRelease(proxy);
            continue;
        }
        model = (uint32_t)(edid[10] | (edid[11] << 8));
        edid_product_name(edid, name, sizeof(name));
        if (model != TARGET_MODEL || strstr(name, "RD280UG") == NULL) {
            CFRelease(service);
            IOObjectRelease(proxy);
            continue;
        }
        if (found) {
            CFRelease(service);
            IOObjectRelease(proxy);
            release_display(out);
            IOObjectRelease(iter);
            fprintf(stderr, "found multiple RD280UG displays\n");
            return 0;
        }
        out->proxy = proxy;
        out->service = service;
        out->chip = proxy_chip_address(proxy);
        out->model = model;
        memcpy(out->name, name, sizeof(out->name));
        found = 1;
    }
    IOObjectRelease(iter);
    return found;
}

static int current_moonhalo(Display *display, uint16_t *value) {
    uint16_t live = 0;
    uint16_t saved = 0;
    int have_live = ddc_read_vcp(display, VCP_MOONHALO, &live);
    int have_saved = load_state(&saved);
    if (have_live && is_known_switch(live) && is_known_mode(live)) {
        *value = live;
        save_state(live);
        return 1;
    }
    if (have_live && is_known_mode(live) && have_saved && is_known_switch(saved)) {
        *value = (uint16_t)((live & 0xff00) | (saved & 0x00ff));
        return 1;
    }
    if (have_saved) {
        *value = saved;
        return 1;
    }
    if (have_live && is_known_mode(live)) {
        *value = (uint16_t)((live & 0xff00) | MH_OFF);
        return 1;
    }
    return 0;
}

static int apply_switch(Display *display, uint16_t sw) {
    uint16_t current = 0;
    uint16_t next;
    uint16_t readback = 0;
    if (sw != MH_OFF && sw != MH_ON && sw != MH_AUTO) {
        return 0;
    }
    if (!current_moonhalo(display, &current)) {
        fprintf(stderr, "failed to read MoonHalo state, check DDC/CI is ON\n");
        return 0;
    }
    next = (uint16_t)((current & 0xff00) | sw);
    if (!is_known_mode(next)) {
        fprintf(stderr, "unexpected MoonHalo light mode\n");
        return 0;
    }
    if (!ddc_write_vcp(display, VCP_MOONHALO, next)) {
        fprintf(stderr, "failed to write MoonHalo state\n");
        return 0;
    }
    usleep(50000);
    if (ddc_read_vcp(display, VCP_MOONHALO, &readback) && is_known_switch(readback) && (readback & 0x00ff) != sw) {
        if (!ddc_write_vcp(display, VCP_MOONHALO, next)) {
            fprintf(stderr, "failed to write MoonHalo state\n");
            return 0;
        }
        usleep(50000);
        if (ddc_read_vcp(display, VCP_MOONHALO, &readback) && is_known_switch(readback) && (readback & 0x00ff) != sw) {
            fprintf(stderr, "MoonHalo did not change to %s\n", switch_name(sw));
            return 0;
        }
    }
    save_state(next);
    printf("%s\n", switch_name(sw));
    return 1;
}

static const char *theme_name(uint16_t value) {
    switch (value & 0x00ff) {
        case THEME_DARK:
            return "dark";
        case THEME_LIGHT:
            return "light";
        default:
            return "other";
    }
}

static int current_theme(Display *display, uint16_t *value) {
    uint16_t live = 0;
    if (!ddc_read_vcp(display, VCP_COLOR_MODE, &live)) {
        return 0;
    }
    *value = (uint16_t)(live & 0x00ff);
    return 1;
}

static int apply_theme(Display *display, uint16_t theme) {
    uint16_t readback = 0;
    if (theme != THEME_DARK && theme != THEME_LIGHT) {
        return 0;
    }
    if (!ddc_write_vcp(display, VCP_COLOR_MODE, theme)) {
        fprintf(stderr, "failed to write color mode\n");
        return 0;
    }
    usleep(80000);
    if (!current_theme(display, &readback) || readback != theme) {
        if (!ddc_write_vcp(display, VCP_COLOR_MODE, theme)) {
            fprintf(stderr, "failed to write color mode\n");
            return 0;
        }
        usleep(80000);
        if (!current_theme(display, &readback) || readback != theme) {
            fprintf(stderr, "color mode did not change to %s\n", theme_name(theme));
            return 0;
        }
    }
    printf("%s\n", theme_name(theme));
    return 1;
}

static void print_usage(const char *argv0) {
    fprintf(stderr, "usage: %s [toggle|on|off|auto|status|theme|dark|light|theme-status]\n", argv0);
}

int main(int argc, char **argv) {
    const char *cmd = "toggle";
    Display display;
    uint16_t current = 0;
    uint16_t next_sw;
    int lock_fd = -1;
    int ok = 0;

    if (argc > 2) {
        print_usage(argv[0]);
        return 1;
    }
    if (argc == 2) {
        cmd = argv[1];
    }
    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "-h") == 0 || strcmp(cmd, "--help") == 0) {
        print_usage(argv[0]);
        return 0;
    }
    if (strcmp(cmd, "toggle") != 0 && strcmp(cmd, "on") != 0 && strcmp(cmd, "off") != 0 &&
        strcmp(cmd, "auto") != 0 && strcmp(cmd, "status") != 0 && strcmp(cmd, "theme") != 0 &&
        strcmp(cmd, "dark") != 0 && strcmp(cmd, "light") != 0 && strcmp(cmd, "theme-status") != 0) {
        print_usage(argv[0]);
        return 1;
    }

    if (!lock_state(&lock_fd)) {
        fprintf(stderr, "failed to lock state file\n");
        return 1;
    }
    if (!find_rd280ug(&display)) {
        fprintf(stderr, "BenQ RD280UG not found or DDC/CI unavailable\n");
        unlock_state(lock_fd);
        return 1;
    }

    if (strcmp(cmd, "status") == 0) {
        if (!current_moonhalo(&display, &current)) {
            fprintf(stderr, "failed to read MoonHalo state, check DDC/CI is ON\n");
        } else {
            printf("%s\n", switch_name(current));
            ok = 1;
        }
    } else if (strcmp(cmd, "toggle") == 0) {
        if (!current_moonhalo(&display, &current)) {
            fprintf(stderr, "failed to read MoonHalo state, check DDC/CI is ON\n");
        } else {
            next_sw = ((current & 0x00ff) == MH_OFF) ? MH_ON : MH_OFF;
            ok = apply_switch(&display, next_sw);
        }
    } else if (strcmp(cmd, "on") == 0) {
        ok = apply_switch(&display, MH_ON);
    } else if (strcmp(cmd, "off") == 0) {
        ok = apply_switch(&display, MH_OFF);
    } else if (strcmp(cmd, "auto") == 0) {
        ok = apply_switch(&display, MH_AUTO);
    } else if (strcmp(cmd, "theme-status") == 0) {
        if (!current_theme(&display, &current)) {
            fprintf(stderr, "failed to read color mode, check DDC/CI is ON\n");
        } else {
            printf("%s\n", theme_name(current));
            ok = 1;
        }
    } else if (strcmp(cmd, "theme") == 0) {
        if (!current_theme(&display, &current)) {
            fprintf(stderr, "failed to read color mode, check DDC/CI is ON\n");
        } else {
            ok = apply_theme(&display, current == THEME_DARK ? THEME_LIGHT : THEME_DARK);
        }
    } else if (strcmp(cmd, "dark") == 0) {
        ok = apply_theme(&display, THEME_DARK);
    } else if (strcmp(cmd, "light") == 0) {
        ok = apply_theme(&display, THEME_LIGHT);
    }

    release_display(&display);
    unlock_state(lock_fd);
    return ok ? 0 : 1;
}
