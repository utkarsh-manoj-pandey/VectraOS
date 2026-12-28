// SPDX-License-Identifier: GPL-3.0-or-later
// Kernel entry: collects what the bootloader left behind, brings subsystems up in order, then starts pid 1.
#include "drivers.h"
#include "fs.h"
#include "../third_party/limine-protocol/limine.h"

#define REQ __attribute__((used, section(".limine_requests"))) volatile
__attribute__((used, section(".limine_requests_start"))) static volatile u64 req_start[] = LIMINE_REQUESTS_START_MARKER;
__attribute__((used, section(".limine_requests_end"))) static volatile u64 req_end[] = LIMINE_REQUESTS_END_MARKER;
static REQ u64 base_rev[] = LIMINE_BASE_REVISION(6);
static REQ struct limine_hhdm_request hhdm_request = { .id = LIMINE_HHDM_REQUEST_ID };
static REQ struct limine_framebuffer_request fb_request = { .id = LIMINE_FRAMEBUFFER_REQUEST_ID };
static REQ struct limine_module_request module_request = { .id = LIMINE_MODULE_REQUEST_ID };
static REQ struct limine_rsdp_request rsdp_request = { .id = LIMINE_RSDP_REQUEST_ID };
static REQ struct limine_executable_cmdline_request cmdline_request = { .id = LIMINE_EXECUTABLE_CMDLINE_REQUEST_ID };
static REQ struct limine_executable_address_request addr_request = { .id = LIMINE_EXECUTABLE_ADDRESS_REQUEST_ID };
static REQ struct limine_date_at_boot_request date_request = { .id = LIMINE_DATE_AT_BOOT_REQUEST_ID };
static REQ struct limine_tsc_frequency_request tsc_request = { .id = LIMINE_TSC_FREQUENCY_REQUEST_ID };
static REQ struct limine_entropy_request entropy_request = { .id = LIMINE_ENTROPY_REQUEST_ID, .value_count = 8 };
static REQ struct limine_firmware_type_request fw_request = { .id = LIMINE_FIRMWARE_TYPE_REQUEST_ID };
REQ struct limine_memmap_request memmap_request = { .id = LIMINE_MEMMAP_REQUEST_ID };
REQ struct limine_mp_request mp_request = { .id = LIMINE_MP_REQUEST_ID, .flags = 1 };

struct boot_info boot;
char hostname[65] = "vectra";
extern u64 __stack_chk_guard;
void fb_dev_init(void);
void blockdev_boot(void);

// ---- command line: space separated words, "key" or "key=value" ----------------------------------
static const char *cmdline_find(const char *key, size_t *len) {
    size_t kl = strlen(key);
    for (const char *p = boot.cmdline; *p;) {
        while (*p == ' ') p++;
        const char *e = p;
        while (*e && *e != ' ') e++;
        if ((size_t)(e - p) >= kl && !memcmp(p, key, kl) && (e - p == (long)kl || p[kl] == '=')) {
            *len = e - p;
            return p;
        }
        p = e;
    }
    return NULL;
}

bool cmdline_has(const char *key) {
    size_t n;
    const char *eq = strchr(key, '='), *p;
    if (!eq) return cmdline_find(key, &n) != NULL;
    char k[32], v[64];
    strlcpy(k, key, MIN(sizeof(k), (size_t)(eq - key) + 1));
    p = cmdline_get(k, v, sizeof(v)) ? v : NULL;
    return p && !strcmp(p, eq + 1);
}

bool cmdline_get(const char *key, char *out, size_t n) {
    size_t l, kl = strlen(key);
    const char *p = cmdline_find(key, &l);
    if (!p || l <= kl) return false;
    strlcpy(out, p + kl + 1, MIN(n, l - kl));
    return true;
}

static void read_boot_info(void) {
    boot.hhdm = hhdm_request.response->offset;
    boot.kernel_phys = addr_request.response->physical_base;
    boot.kernel_virt = addr_request.response->virtual_base;
    if (rsdp_request.response) {
        u64 a = (u64)rsdp_request.response->address;
        boot.rsdp_phys = a >= boot.hhdm ? a - boot.hhdm : a;
    }
    if (cmdline_request.response && cmdline_request.response->cmdline)
        strlcpy(boot.cmdline, cmdline_request.response->cmdline, sizeof(boot.cmdline));
    if (date_request.response) boot.boot_time = date_request.response->timestamp;
    if (tsc_request.response) boot.tsc_hz = tsc_request.response->frequency;
    if (fw_request.response) boot.uefi = fw_request.response->firmware_type != LIMINE_FIRMWARE_TYPE_X86BIOS;
    if (entropy_request.response)
        for (u64 i = 0; i < MIN(entropy_request.response->value_count, 8UL); i++)
            boot.entropy[i] = entropy_request.response->values[i];
    if (module_request.response)
        for (u64 i = 0; i < module_request.response->module_count && i < ARRAY_LEN(boot.modules); i++) {
            struct limine_file *f = module_request.response->modules[i];
            struct boot_module *m = &boot.modules[boot.nmodules++];
            m->phys = (u64)f->address - boot.hhdm;
            m->size = f->size;
            strlcpy(m->name, f->string && *f->string ? f->string : f->path, sizeof(m->name));
        }
    if (fb_request.response && fb_request.response->framebuffer_count) {
        struct limine_framebuffer *f = fb_request.response->framebuffers[0];
        boot.fb_phys = (u64)f->address - boot.hhdm;
        boot.fb_width = f->width;
        boot.fb_height = f->height;
        boot.fb_pitch = f->pitch;
        boot.fb_bpp = f->bpp;
        boot.fb_rs = f->red_mask_shift;
        boot.fb_gs = f->green_mask_shift;
        boot.fb_bs = f->blue_mask_shift;
        boot.fb_rsz = f->red_mask_size;
        boot.fb_gsz = f->green_mask_size;
        boot.fb_bsz = f->blue_mask_size;
    }
}

// Mounts the pseudo filesystems and the read-only system image, then hands over to userland.
static void startup(void *arg) {
    (void)arg;
    tty_init();
    dev_misc_init();
    fb_dev_init();
    serial_late_init();
    flusher_start();
    fb_splash_progress(0);
    input_init();
    net_init();
    audio_init();
    pci_init();
    fb_splash_progress(30);
    usb_init();
    ps2_init();  // the firmware has stopped to act as one for USB keyboards
    acpi_dev_init();
    fb_splash_progress(45);
    static const char *const dirs[] = { "/dev", "/proc", "/sys", "/system", "/run", "/tmp", "/mnt", "/root" };
    for (u32 i = 0; i < ARRAY_LEN(dirs); i++) vfs_mkdir(dirs[i], 0755);
    vfs_mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
    vfs_mkdir("/dev/pts", 0755);
    vfs_mkdir("/dev/shm", 01777);
    vfs_mount("proc", "/proc", "proc", 0, NULL);
    vfs_mount("sysfs", "/sys", "sysfs", 0, NULL);
    sysfs_populate();
    vfs_mount("tmpfs", "/run", "tmpfs", 0, "mode=755");
    vfs_mount("tmpfs", "/tmp", "tmpfs", 0, "mode=1777");
    vfs_mount("tmpfs", "/dev/shm", "tmpfs", 0, "mode=1777");
    struct dentry *d = path_get("/tmp", LOOKUP_FOLLOW);
    if (!IS_ERR(d)) {
        d->inode->mode = S_IFDIR | 01777;
        dput(d);
    }
    static const char *const links[][2] = { { "/proc/self/fd", "/dev/fd" }, { "/proc/self/fd/0", "/dev/stdin" },
        { "/proc/self/fd/1", "/dev/stdout" }, { "/proc/self/fd/2", "/dev/stderr" }, { "pts/ptmx", "/dev/ptmx.link" },
        { "/system/bin", "/bin" } };
    for (u32 i = 0; i < ARRAY_LEN(links); i++)
        if (i != 4) vfs_symlink(links[i][0], links[i][1]);
    char init[128] = "/system/bin/init";
    for (int i = 0; i < boot.nmodules; i++) {
        struct boot_module *m = &boot.modules[i];
        if (strcmp(m->name, "system")) continue;
        ramdisk_create("system", phys_to_virt(m->phys), m->size, true);
        int e = vfs_mount("/dev/system", "/system", "vecfs", 1, NULL);
        if (e) panic("cannot mount the system image (error %d)", -e);
    }
    cmdline_get("init", init, sizeof(init));
    fb_splash_progress(60);
    kprintf("boot: %lu MiB RAM, %lu MiB free, starting %s\n", ram_pages / 256, free_page_count / 256, init);
    spawn_init(init);
}

static void kmain_on_idle_stack(void) {
    bkl_lock();
    pmm_reclaim_boot_memory_prepare();
    vfs_init();
    smp_start_others();
    pmm_reclaim_boot_memory();  // nothing refers to bootloader memory any more
    kthread_create(startup, NULL, "startup");
    idle_loop();
}

void __noreturn kmain(void) {
    if (!LIMINE_BASE_REVISION_SUPPORTED(base_rev))
        for (;;) asm volatile("cli; hlt");
    serial_init();
    cpu_detect();
    read_boot_info();
    cpu_setup_this(0);
    pmm_init();
    vmm_init();
    slab_init();
    fb_init();
    kprintf("VectraOS " VECTRA_VERSION " on %s (%s boot)\n", cpu_feat.model[0] ? cpu_feat.model : cpu_feat.vendor,
        boot.uefi ? "UEFI" : "BIOS");
    if (!cpu_feat.nx) kprintf("cpu: no NX support, memory protection is weaker\n");
    acpi_init();
    time_init();
    apic_init_bsp();
    sched_init();
    asm volatile(
        "mov %0,%%rsp; xor %%ebp,%%ebp; push $0; jmp *%1" ::"r"(cpus[0].idle->kstack), "r"(kmain_on_idle_stack));
    __builtin_unreachable();
}
