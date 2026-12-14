/*
 * keshOS — Cookie
 * ──────────────────────────────────────────────
 * Author: Danila_Dev13
 * Email: dansensey13@gmail.com
 * Contact: daniladev13@gmail.com
 *
 * Copyright (c) 2026 SneakDeak Technologies
 * ──────────────────────────────────────────────
 */

#include "loader.hpp"

extern "C" void *memcpy(void *, const void *, size_t);
extern "C" void *memset(void *, int, size_t);

namespace gogo {

constexpr uint64_t huge_size = 0x200000;
constexpr uint64_t kernel_min = 0xffffffff80000000ull;
constexpr uint64_t kernel_max = kernel_min + 0x08000000;
constexpr uint64_t direct_limit = 0x800000000000ull;
constexpr uint64_t present = 1, writable = 2, uncached = 24, huge = 128;
constexpr uint64_t no_execute = uint64_t(1) << 63;
constexpr uint64_t address_mask = 0x000ffffffffff000ull;

struct ElfHeader {
    uint8_t ident[16];
    uint16_t type, machine;
    uint32_t version;
    uint64_t entry, phoff, shoff;
    uint32_t flags;
    uint16_t ehsize, phsize, phcount, shsize, shcount, shindex;
};

struct Segment {
    uint32_t type, flags;
    uint64_t offset, address, physical, files, memory, align;
};

struct Executable {
    const ElfHeader *header;
    const Segment *segments;
    uint64_t base, end;
};

struct Request {
    uint64_t id[4];
    uint64_t revision;
    void *response;
};

static_assert(sizeof(ElfHeader) == 64 && sizeof(Segment) == 56 && sizeof(Request) == 48);

struct File {
    Blob blob{};
    ~File() { release(blob); }
};

static uint64_t page_down(uint64_t n, uint64_t size = page_size) { return n & ~(size - 1); }
static uint64_t page_up(uint64_t n, uint64_t size = page_size) { return page_down(n + size - 1, size); }

static bool within(uint64_t start, uint64_t count, uint64_t limit)
{
    return start <= limit && count <= limit - start;
}

static const char *parse_elf(const Blob &file, Executable &elf)
{
    if (file.size < sizeof(ElfHeader)) return "Kernel is not an ELF64 executable.";
    auto *header = static_cast<const ElfHeader *>(file.data);
    const uint8_t *id = header->ident;
    if (id[0] != 0x7f || id[1] != 'E' || id[2] != 'L' || id[3] != 'F' ||
        id[4] != 2 || id[5] != 1 || id[6] != 1 || header->type != 2 ||
        header->machine != 62 || header->version != 1 || header->ehsize != sizeof(ElfHeader))
        return "Kernel is not a little-endian x86-64 ELF64 executable.";
    if (!header->phcount || header->phcount > 32 || header->phsize != sizeof(Segment) ||
        header->phoff % alignof(Segment) ||
        !within(header->phoff, uint64_t(header->phcount) * sizeof(Segment), file.size))
        return "Invalid ELF program header table.";
    auto *segments = reinterpret_cast<const Segment *>(static_cast<const uint8_t *>(file.data) + header->phoff);
    uint64_t first = kernel_max, last = 0;
    bool executable_entry = false;
    for (unsigned i = 0; i < header->phcount; i++) {
        const auto &segment = segments[i];
        if (segment.type == 2 || segment.type == 3) return "Dynamic ELF kernels are not supported.";
        if (segment.type != 1 || (!segment.memory && !segment.files)) continue;
        if (segment.address < kernel_min || !within(segment.address, segment.memory, kernel_max) ||
            !within(segment.offset, segment.files, file.size) || segment.files > segment.memory ||
            (segment.flags & 3) == 3 ||
            (segment.align > 1 && ((segment.align & (segment.align - 1)) ||
             segment.address % segment.align != segment.offset % segment.align)))
            return "Invalid ELF load segment.";
        uint64_t low = page_down(segment.address), high = page_up(segment.address + segment.memory);
        for (unsigned prev = 0; prev < i; prev++) {
            const auto &other = segments[prev];
            if (other.type == 1 && other.memory && low < page_up(other.address + other.memory) &&
                page_down(other.address) < high) return "ELF load segments overlap.";
        }
        if (low < first) first = low;
        if (high > last) last = high;
        if ((segment.flags & 1) && header->entry >= segment.address &&
            header->entry - segment.address < segment.files) executable_entry = true;
    }
    if (!executable_entry || last <= first) return "ELF entry is outside executable kernel data.";
    elf = {header, segments, first, last};
    return nullptr;
}

struct Arena {
    struct Region { EFI_PHYSICAL_ADDRESS base; UINTN pages; };
    Region regions[192]{};
    unsigned count = 0;

    ~Arena() {
        while (count) {
            const auto &r = regions[--count];
            services->FreePages(r.base, r.pages);
        }
    }

    void *alloc(uint64_t size, uint64_t max_address = 0xffffffffull) {
        if (!size || count == sizeof(regions) / sizeof(regions[0])) return nullptr;
        EFI_PHYSICAL_ADDRESS base = max_address;
        UINTN pages = page_up(size) / page_size;
        if (EFI_ERROR(services->AllocatePages(AllocateMaxAddress, EfiLoaderData, pages, &base))) return nullptr;
        regions[count++] = {base, pages};
        auto *result = reinterpret_cast<void *>(base);
        memset(result, 0, pages * page_size);
        return result;
    }
};

struct Paging {
    Arena &arena;
    uint64_t *root;

    uint64_t *table(uint64_t *parent, unsigned index) {
        uint64_t &entry = parent[index];
        if (!(entry & present)) {
            void *page = arena.alloc(page_size);
            if (!page) return nullptr;
            entry = reinterpret_cast<uint64_t>(page) | present | writable;
        }
        if (entry & huge) return nullptr;
        return reinterpret_cast<uint64_t *>(entry & address_mask);
    }

    bool map(uint64_t address, uint64_t physical, uint64_t flags, bool large) {
        auto *pdpt = table(root, (address >> 39) & 511);
        if (!pdpt) return false;
        auto *pd = table(pdpt, (address >> 30) & 511);
        if (!pd) return false;
        unsigned index = (address >> 21) & 511;
        if (large) {
            uint64_t &entry = pd[index];
            if (entry & present) return (entry & address_mask) == physical && (entry & huge);
            entry = physical | flags | huge | present;
            return true;
        }
        auto *pt = table(pd, index);
        if (!pt) return false;
        uint64_t &entry = pt[(address >> 12) & 511];
        if (entry & present) return entry == (physical | flags | present);
        entry = physical | flags | present;
        return true;
    }

    bool direct_range(uint64_t base, uint64_t end, uint64_t framebuffer_base, uint64_t framebuffer_end) {
        if (end > direct_limit || base > end) return false;
        for (uint64_t p = page_down(base, huge_size); p < end; p += huge_size) {
            bool mmio = (p < framebuffer_end && framebuffer_base < p + huge_size) ||
                        (p >= 0xfec00000 && p < 0x100000000ull);
            if (!map(direct_base + p, p, writable | (mmio ? uncached : 0), true)) return false;
        }
        return true;
    }
};

struct Map {
    alignas(8) static inline uint8_t buffer[128 * 1024];
    UINTN size, stride, key;
    UINT32 version;

    bool read() {
        size = sizeof(buffer);
        return !EFI_ERROR(services->GetMemoryMap(&size, reinterpret_cast<EFI_MEMORY_DESCRIPTOR *>(buffer),
                                                &key, &stride, &version)) &&
               stride >= sizeof(EFI_MEMORY_DESCRIPTOR) && size % stride == 0;
    }
    const EFI_MEMORY_DESCRIPTOR &at(UINTN offset) const {
        return *reinterpret_cast<const EFI_MEMORY_DESCRIPTOR *>(buffer + offset);
    }
};

struct Range { uint64_t start, end; };

struct Startup {
    uint64_t trampoline;
    uint64_t apic;
    uint64_t ticks_per_us;
    uint64_t image_start, image_end;
    uint64_t stacks[max_cpus];
};

struct Data {
    limine_memmap_response memory;
    limine_memmap_entry map[2048];
    limine_memmap_entry *map_pointers[2048];
    limine_framebuffer framebuffer;
    limine_framebuffer *fb_pointer;
    limine_video_mode modes[64];
    limine_video_mode *mode_pointers[64];
    limine_framebuffer_response display;
    limine_rsdp_response rsdp;
    limine_smp_response smp;
    limine_smp_info cpu[max_cpus];
    limine_smp_info *cpu_pointers[max_cpus];
    limine_module_response modules;
    limine_file files[max_modules];
    limine_file *file_pointers[max_modules];
    limine_hhdm_response hhdm;
    limine_firmware_type_response firmware;
    limine_bootloader_info_response loader;
    limine_kernel_address_response kernel;
    limine_executable_cmdline_response cmdline;
    char module_paths[max_modules][128];
    char command[128];
    char name[8];
    char version[5];
    char empty[1];
    Startup startup;
    Range occupied[max_modules + 1];
};

static uint64_t memory_kind(UINT32 type)
{
    switch (type) {
        case EfiConventionalMemory: return LIMINE_MEMMAP_USABLE;
        case EfiLoaderCode: case EfiLoaderData:
        case EfiBootServicesCode: case EfiBootServicesData:
            return LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE;
        case EfiACPIReclaimMemory: return LIMINE_MEMMAP_ACPI_RECLAIMABLE;
        case EfiACPIMemoryNVS: return LIMINE_MEMMAP_ACPI_NVS;
        case EfiUnusableMemory: return LIMINE_MEMMAP_BAD_MEMORY;
        default: return LIMINE_MEMMAP_RESERVED;
    }
}

static bool add_range(Data &data, uint64_t start, uint64_t end, uint64_t type)
{
    if (start >= end) return true;
    uint64_t &n = data.memory.entry_count;
    if (n && data.map[n - 1].type == type && data.map[n - 1].base + data.map[n - 1].length == start) {
        data.map[n - 1].length += end - start;
        return true;
    }
    if (n >= sizeof(data.map) / sizeof(data.map[0])) return false;
    data.map[n] = {start, end - start, type};
    data.map_pointers[n] = direct(&data.map[n]);
    ++n;
    return true;
}

static bool export_map(const Map &map, Data &data)
{
    data.memory = {0, 0, direct(data.map_pointers)};
    UINTN descriptors[2048];
    if (map.size / map.stride > sizeof(descriptors) / sizeof(descriptors[0])) return false;
    unsigned count = 0;
    for (UINTN offset = 0; offset < map.size; offset += map.stride) {
        unsigned i = count++;
        while (i && map.at(descriptors[i - 1]).PhysicalStart > map.at(offset).PhysicalStart) {
            descriptors[i] = descriptors[i - 1];
            --i;
        }
        descriptors[i] = offset;
    }
    uint64_t fb_start = page_down(graphics->Mode->FrameBufferBase);
    uint64_t fb_end = page_up(graphics->Mode->FrameBufferBase + graphics->Mode->FrameBufferSize);
    for (unsigned i = 0; i < count; i++) {
        const auto &descriptor = map.at(descriptors[i]);
        uint64_t at = descriptor.PhysicalStart;
        if (descriptor.NumberOfPages > (uint64_t(-1) - at) / page_size)
            return false;
        uint64_t end = at + descriptor.NumberOfPages * page_size;
        while (at < end) {
            uint64_t next = end, type = memory_kind(descriptor.Type);
            auto overlay = [&](uint64_t low, uint64_t high, uint64_t kind) {
                if (at < low && low < next) next = low;
                if (at >= low && at < high) {
                    if (high < next) next = high;
                    type = kind;
                }
            };
            overlay(0, 0x100000, LIMINE_MEMMAP_RESERVED);
            for (unsigned range = 0; range <= config.count; range++)
                overlay(data.occupied[range].start, data.occupied[range].end, LIMINE_MEMMAP_KERNEL_AND_MODULES);
            overlay(fb_start, fb_end, LIMINE_MEMMAP_FRAMEBUFFER);
            if (!add_range(data, at, next, type)) return false;
            at = next;
        }
    }
    for (unsigned i = 0; i < data.memory.entry_count; i++)
        if (data.map[i].type == LIMINE_MEMMAP_USABLE && data.map[i].length >= 0x80000) return true;
    return false;
}

static bool id_is(const Request &request, const uint64_t (&id)[4])
{
    for (unsigned i = 0; i < 4; i++) if (request.id[i] != id[i]) return false;
    return true;
}

static bool wire(const Executable &elf, uint8_t *loaded_kernel, Data &data)
{
    unsigned mandatory = 0;
    for (unsigned p = 0; p < elf.header->phcount; p++) {
        const auto &segment = elf.segments[p];
        if (segment.type != 1 || !(segment.flags & 2) || segment.files < sizeof(Request)) continue;
        auto *contents = loaded_kernel + segment.address - elf.base;
        for (uint64_t i = 0; i <= segment.files - sizeof(Request); i += 8) {
            auto &request = *reinterpret_cast<Request *>(contents + i);
            if (request.id[0] != uint64_t(0xc7b1dd30df4c8b88ull) ||
                request.id[1] != uint64_t(0x0a82e883a194f07bull)) continue;
            if (id_is(request, LIMINE_MEMMAP_REQUEST)) { request.response = direct(&data.memory); mandatory |= 1; }
            else if (id_is(request, LIMINE_FRAMEBUFFER_REQUEST)) { request.response = direct(&data.display); mandatory |= 2; }
            else if (id_is(request, LIMINE_RSDP_REQUEST)) { request.response = direct(&data.rsdp); mandatory |= 4; }
            else if (id_is(request, LIMINE_SMP_REQUEST)) { request.response = direct(&data.smp); mandatory |= 8; }
            else if (id_is(request, LIMINE_MODULE_REQUEST)) request.response = direct(&data.modules);
            else if (id_is(request, LIMINE_HHDM_REQUEST)) request.response = direct(&data.hhdm);
            else if (id_is(request, LIMINE_BOOTLOADER_INFO_REQUEST)) request.response = direct(&data.loader);
            else if (id_is(request, LIMINE_FIRMWARE_TYPE_REQUEST)) request.response = direct(&data.firmware);
            else if (id_is(request, LIMINE_KERNEL_ADDRESS_REQUEST)) request.response = direct(&data.kernel);
            else if (id_is(request, LIMINE_EXECUTABLE_CMDLINE_REQUEST)) request.response = direct(&data.cmdline);
        }
    }
    return mandatory == 15;
}

static bool video_ready()
{
    if (!graphics || !graphics->Mode || !graphics->Mode->Info || !graphics->Mode->FrameBufferBase ||
        !compatible_mode(*graphics->Mode->Info)) return false;
    const auto &mode = *graphics->Mode;
    return within(mode.FrameBufferBase, mode.FrameBufferSize, direct_limit) &&
           mode.FrameBufferSize >= uint64_t(mode.Info->PixelsPerScanLine) * mode.Info->VerticalResolution * 4;
}

static uint32_t bsp_id()
{
    uint32_t a, b, c, d;
    asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(1), "c"(0));
    return b >> 24;
}

static uint64_t read_msr(uint32_t reg)
{
    uint32_t low, high;
    asm volatile("rdmsr" : "=a"(low), "=d"(high) : "c"(reg));
    return uint64_t(high) << 32 | low;
}

static uint64_t tsc()
{
    uint32_t lo, hi;
    asm volatile("rdtsc" : "=a"(lo), "=d"(hi));
    return uint64_t(hi) << 32 | lo;
}

static uint32_t value32(const void *where)
{
    uint32_t result;
    memcpy(&result, where, sizeof(result));
    return result;
}

static uint64_t value64(const void *where)
{
    uint64_t result;
    memcpy(&result, where, sizeof(result));
    return result;
}

static const uint8_t *sdt(uint64_t address, uint32_t signature)
{
    if (!address || address >= direct_limit) return nullptr;
    auto *p = reinterpret_cast<const uint8_t *>(address);
    if (value32(p) != signature) return nullptr;
    uint32_t bytes = value32(p + 4);
    if (bytes < 36 || bytes > 1024 * 1024 || !within(address, bytes, direct_limit)) return nullptr;
    uint8_t sum = 0;
    for (uint32_t i = 0; i < bytes; i++) sum = static_cast<uint8_t>(sum + p[i]);
    return sum == 0 ? p : nullptr;
}

static const uint8_t *find_table(const uint8_t *rsdp, uint32_t signature)
{
    const uint8_t *root = rsdp[15] >= 2 ? sdt(value64(rsdp + 24), 0x54445358) : nullptr;
    unsigned stride = 8;
    if (!root) {
        root = sdt(value32(rsdp + 16), 0x54445352);
        stride = 4;
    }
    if (!root) return nullptr;
    uint32_t bytes = value32(root + 4);
    for (uint32_t i = 36; i + stride <= bytes; i += stride) {
        uint64_t base = stride == 8 ? value64(root + i) : value32(root + i);
        if (auto *table = sdt(base, signature)) return table;
    }
    return nullptr;
}

static bool map_interrupt_registers(Paging &paging, const uint8_t *rsdp)
{
    auto identity = [&](uint64_t address) {
        uint64_t page = page_down(address);
        return address && page < (uint64_t(1) << 47) &&
            paging.map(page, page, writable | uncached | no_execute, false);
    };
    if (!identity(0xfee00000)) return false;
    if (auto *table = find_table(rsdp, 0x43495041)) {
        uint32_t bytes = value32(table + 4);
        if (bytes < 44 || !identity(value32(table + 36))) return false;
        for (uint32_t i = 44; i + 2 <= bytes;) {
            const uint8_t *e = table + i;
            unsigned length = e[1];
            if (length < 2 || length > bytes - i) return false;
            if (e[0] == 1 && length >= 12 && !identity(value32(e + 4))) return false;
            if (e[0] == 5 && length >= 12 && !identity(value64(e + 4))) return false;
            i += length;
        }
    }
    if (auto *hpet = find_table(rsdp, 0x54455048)) {
        if (value32(hpet + 4) >= 56 && hpet[40] == 0 && !identity(value64(hpet + 44)))
            return false;
    }
    return true;
}

static void discover_processors(Data &data, const void *rsdp)
{
    const uint8_t *table = find_table(static_cast<const uint8_t *>(rsdp), 0x43495041);
    if (!table) return;
    uint32_t bytes = value32(table + 4);
    for (uint32_t i = 44; i + 2 <= bytes && data.smp.cpu_count < max_cpus;) {
        const uint8_t *e = table + i;
        uint32_t length = e[1];
        if (length < 2 || length > bytes - i) break;
        uint32_t id = 0, uid = 0, flags = 0;
        if (e[0] == 0 && length >= 8) {
            uid = e[2];
            id = e[3];
            flags = value32(e + 4);
        } else if (e[0] == 9 && length >= 16) {
            id = value32(e + 4);
            flags = value32(e + 8);
            uid = value32(e + 12);
        }
        i += length;
        if (!(flags & 1) || id >= 255) continue;
        if (id == data.smp.bsp_lapic_id) {
            data.cpu[0].processor_id = uid;
            continue;
        }
        bool duplicate = false;
        for (unsigned j = 1; j < data.smp.cpu_count; j++)
            if (data.cpu[j].lapic_id == id) duplicate = true;
        if (duplicate) continue;
        unsigned slot = static_cast<unsigned>(data.smp.cpu_count++);
        data.cpu[slot].processor_id = uid;
        data.cpu[slot].lapic_id = id;
        data.cpu_pointers[slot] = direct(&data.cpu[slot]);
    }
}

#pragma pack(push, 1)
struct Trampoline {
    uint8_t jump[8];
    uint32_t root;
    uint16_t gdt_size;
    uint32_t gdt;
    uint32_t protected_entry;
    uint16_t protected_cs;
    uint32_t long_entry;
    uint16_t long_cs;
    uint16_t pad;
    uint64_t stack;
    uint64_t processor;
    volatile uint32_t ready;
};
#pragma pack(pop)
static_assert(offsetof(Trampoline, stack) == 32 && offsetof(Trampoline, ready) == 48);

static void prepare_processors(Arena &arena, Data &data, const void *rsdp, uint64_t apic_msr)
{
    discover_processors(data, rsdp);
    if (data.smp.cpu_count < 2) return;
    auto *page = static_cast<Trampoline *>(arena.alloc(page_size, 0x9ffff));
    size_t bytes = static_cast<size_t>(ap_image_end - ap_image_start);
    if (!page || bytes > page_size || bytes < sizeof(Trampoline)) {
        serial("GO-GO: no low memory for AP startup; using the bootstrap CPU.\r\n");
        data.smp.cpu_count = 1;
        return;
    }
    memcpy(page, ap_image_start, bytes);
    uint64_t physical = reinterpret_cast<uint64_t>(page);
    page->gdt += static_cast<uint32_t>(physical);
    page->protected_entry += static_cast<uint32_t>(physical);
    page->long_entry += static_cast<uint32_t>(physical);
    data.startup.trampoline = physical;
    data.startup.apic = apic_msr & address_mask;
    for (unsigned i = 1; i < data.smp.cpu_count; i++) {
        auto *stack = static_cast<uint8_t *>(arena.alloc(64 * 1024));
        if (!stack) {
            serial("GO-GO: AP stack allocation failed; limiting the CPU count.\r\n");
            data.smp.cpu_count = i;
            break;
        }
        data.startup.stacks[i] = reinterpret_cast<uint64_t>(direct(stack + 64 * 1024));
    }
    uint64_t before = tsc();
    services->Stall(10000);
    uint64_t ticks = (tsc() - before) / 10000;
    data.startup.ticks_per_us = ticks ? ticks : 1000;
}

static void sleep_us(uint64_t ticks, unsigned us)
{
    uint64_t before = tsc();
    while (tsc() - before < ticks * us) asm volatile("pause");
}

static bool apic_idle(volatile uint32_t *apic, uint64_t ticks)
{
    const uint64_t start = tsc();
    while (apic[0x300 / 4] & 0x1000) {
        if (tsc() - start > ticks * 20000) return false;
        asm volatile("pause");
    }
    return true;
}

static bool ipi(volatile uint32_t *apic, uint32_t destination, uint32_t command, uint64_t ticks)
{
    if (!apic_idle(apic, ticks)) return false;
    apic[0x310 / 4] = destination << 24;
    apic[0x300 / 4] = command;
    return apic_idle(apic, ticks);
}

static bool ap_online(volatile Trampoline *page, uint64_t ticks, unsigned us)
{
    uint64_t start = tsc();
    do {
        if (page->ready) return true;
        asm volatile("pause");
    } while (tsc() - start < ticks * us);
    return false;
}

static void drop_identity(uint64_t root, uint64_t address)
{
    if (!address) return;
    auto *entries = reinterpret_cast<volatile uint64_t *>(root + direct_base);
    for (unsigned shift = 39; shift >= 21; shift -= 9) {
        uint64_t entry = entries[(address >> shift) & 511];
        if (!(entry & present) || (entry & huge)) return;
        entries = reinterpret_cast<volatile uint64_t *>((entry & address_mask) + direct_base);
    }
    entries[(address >> 12) & 511] = 0;
}

extern "C" [[noreturn]] void start_processors(Data *data, uint64_t root, uint64_t entry)
{
    const Startup &start = data->startup;
    if (data->smp.cpu_count > 1) {
        auto *page = reinterpret_cast<volatile Trampoline *>(direct_base + start.trampoline);
        auto *apic = reinterpret_cast<volatile uint32_t *>(direct_base + start.apic);
        uint64_t ticks = start.ticks_per_us;
        uint32_t sipi = 0x600 | static_cast<uint32_t>(start.trampoline >> 12);
        page->root = static_cast<uint32_t>(root);
        for (unsigned i = 1; i < data->smp.cpu_count; i++) {
            uint32_t id = data->cpu[i].lapic_id;
            page->stack = start.stacks[i];
            page->processor = reinterpret_cast<uint64_t>(&data->cpu[i]);
            page->ready = 0;
            asm volatile("mfence" ::: "memory");
            bool ok = ipi(apic, id, 0xc500, ticks);
            sleep_us(ticks, 10000);
            ok = ok && ipi(apic, id, 0x8500, ticks);
            sleep_us(ticks, 200);
            ok = ok && ipi(apic, id, sipi, ticks);
            if (ok && !ap_online(page, ticks, 200))
                ok = ipi(apic, id, sipi, ticks) && ap_online(page, ticks, 100000);
            if (!ok) {
                ipi(apic, id, 0xc500, ticks);
                data->smp.cpu_count = i;
                serial("GO-GO: AP startup timed out; booting with the CPUs that answered.\r\n");
                break;
            }
        }
    }
    char n[24];
    decimal(n, data->smp.cpu_count);
    serial("GO-GO: xAPIC CPUs ready: ");
    serial(n);
    serial("\r\n");
    for (uint64_t p = start.image_start; p < start.image_end; p += page_size)
        drop_identity(root, p);
    drop_identity(root, start.trampoline);
    asm volatile("mov %0,%%cr3" :: "r"(root) : "memory");
    jump_to_kernel(start.stacks[0], entry);
}

static void init_data(Data &data, const Executable &elf, uint64_t kernel_base, const void *rsdp)
{
    const auto &mode = *graphics->Mode;
    const auto &info = *mode.Info;
    data.framebuffer.address = reinterpret_cast<void *>(direct_base + mode.FrameBufferBase);
    data.framebuffer.width = info.HorizontalResolution;
    data.framebuffer.height = info.VerticalResolution;
    data.framebuffer.pitch = uint64_t(info.PixelsPerScanLine) * 4;
    data.framebuffer.bpp = 32;
    data.framebuffer.memory_model = LIMINE_FRAMEBUFFER_RGB;
    data.framebuffer.red_mask_size = data.framebuffer.green_mask_size = data.framebuffer.blue_mask_size = 8;
    data.framebuffer.red_mask_shift = 16;
    data.framebuffer.green_mask_shift = 8;
    data.fb_pointer = direct(&data.framebuffer);
    data.framebuffer.modes = direct(data.mode_pointers);
    for (UINT32 i = 0; i < mode.MaxMode && data.framebuffer.mode_count < 64; ++i)
    {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *candidate = nullptr;
        UINTN bytes = 0;
        if (EFI_ERROR(graphics->QueryMode(graphics, i, &bytes, &candidate)) || !candidate)
            continue;
        if (bytes >= sizeof(*candidate) && compatible_mode(*candidate))
        {
            unsigned slot = data.framebuffer.mode_count++;
            data.modes[slot] = {uint64_t(candidate->PixelsPerScanLine) * 4,
                                candidate->HorizontalResolution, candidate->VerticalResolution,
                                32, LIMINE_FRAMEBUFFER_RGB, 8, 16, 8, 8, 8, 0};
            data.mode_pointers[slot] = direct(&data.modes[slot]);
        }
        services->FreePool(candidate);
    }
    data.display = {1, 1, direct(&data.fb_pointer)};
    data.rsdp = {0, const_cast<void *>(rsdp)};
    uint32_t cpu = bsp_id();
    data.cpu[0].lapic_id = cpu;
    data.cpu[0].processor_id = cpu;
    data.cpu_pointers[0] = direct(&data.cpu[0]);
    data.smp = {0, 0, cpu, 1, direct(data.cpu_pointers)};
    data.modules = {0, config.count, direct(data.file_pointers)};
    data.hhdm = {0, direct_base};
    data.firmware = {0, LIMINE_FIRMWARE_TYPE_UEFI64};
    memcpy(data.name, "Go-Go!", 7);
    memcpy(data.version, "0.1", 4);
    data.loader = {0, direct(data.name), direct(data.version)};
    data.kernel = {0, kernel_base, elf.base};
    memcpy(data.command, config.command, sizeof(data.command));
    data.cmdline = {0, direct(data.command)};
    data.occupied[0] = {kernel_base, kernel_base + elf.end - elf.base};
}

static const char *read_kernel(File &file, Executable &elf)
{
    EFI_STATUS status = read_file(config.kernel, 64 * 1024 * 1024, file.blob);
    if (EFI_ERROR(status)) return file_error(status, true);
    if (const char *error = parse_elf(file.blob, elf)) return error;
    if (config.check_crc) {
        UINT32 crc = 0;
        if (EFI_ERROR(services->CalculateCrc32(file.blob.data, file.blob.size, &crc)))
            return "Firmware could not calculate the kernel checksum.";
        if (crc != config.kernel_crc) return "Kernel checksum mismatch. Restore the kernel file.";
    }
    return nullptr;
}

const char *diagnose()
{
    File file;
    Executable elf{};
    if (const char *error = read_kernel(file, elf)) return error;
    if (!video_ready()) return "No compatible 32-bit BGR GOP framebuffer.";
    if (!acpi_root()) return "ACPI RSDP is missing or has a bad checksum.";
    Map map{};
    if (!map.read()) return "Could not read the UEFI memory map.";
    for (unsigned i = 0; i < config.count; i++) {
        File module;
        EFI_STATUS status = read_file(config.modules[i], 32 * 1024 * 1024, module.blob);
        if (EFI_ERROR(status)) return file_error(status, false);
    }
    return "Checks passed: ELF64, GOP, ACPI, memory map and configured modules.";
}

static const char *load_modules(Arena &arena, Data &data)
{
    for (unsigned i = 0; i < config.count; i++) {
        File module;
        EFI_STATUS status = read_file(config.modules[i], 32 * 1024 * 1024, module.blob);
        if (EFI_ERROR(status)) return file_error(status, false);
        uint64_t size = module.blob.size ? module.blob.size : 1;
        void *target = arena.alloc(size);
        if (!target) return "Not enough memory for the boot modules.";
        memcpy(target, module.blob.data, module.blob.size);
        memcpy(data.module_paths[i], config.modules[i], sizeof(config.modules[0]));
        data.files[i].address = direct(target);
        data.files[i].size = module.blob.size;
        data.files[i].path = direct(data.module_paths[i]);
        data.files[i].cmdline = direct(data.empty);
        data.file_pointers[i] = direct(&data.files[i]);
        uint64_t base = reinterpret_cast<uint64_t>(target);
        data.occupied[i + 1] = {base, base + page_up(size)};
    }
    return nullptr;
}

static bool build_tables(Paging &paging, const Executable &elf, uint64_t kernel, Startup &startup, const void *rsdp)
{
    Map map{};
    if (!map.read()) return false;
    uint64_t framebuffer = graphics->Mode->FrameBufferBase;
    uint64_t framebuffer_end = framebuffer + graphics->Mode->FrameBufferSize;
    if (!paging.direct_range(0, 0x100000000ull, framebuffer, framebuffer_end) ||
        !paging.direct_range(framebuffer, framebuffer_end, framebuffer, framebuffer_end)) return false;
    for (UINTN i = 0; i < map.size; i += map.stride) {
        const auto &d = map.at(i);
        if (d.Type == EfiMemoryMappedIOPortSpace || d.Type == EfiUnusableMemory ||
            d.NumberOfPages > (uint64_t(-1) - d.PhysicalStart) / page_size) continue;
        uint64_t end = d.PhysicalStart + d.NumberOfPages * page_size;
        if (end > 0x100000000ull && d.PhysicalStart < direct_limit &&
            !paging.direct_range(d.PhysicalStart, end, framebuffer, framebuffer_end)) return false;
    }
    if (startup.trampoline && !paging.map(startup.trampoline, startup.trampoline, 0, false)) return false;
    if (startup.apic && !paging.direct_range(startup.apic, startup.apic + page_size, framebuffer, framebuffer_end)) return false;
    for (unsigned p = 0; p < elf.header->phcount; p++) {
        const auto &segment = elf.segments[p];
        if (segment.type != 1 || !segment.memory) continue;
        uint64_t flags = ((segment.flags & 2) ? writable : 0) | ((segment.flags & 1) ? 0 : no_execute);
        for (uint64_t i = page_down(segment.address); i < segment.address + segment.memory; i += page_size)
            if (!paging.map(i, kernel + i - elf.base, flags, false)) return false;
    }
    if (!map_interrupt_registers(paging, static_cast<const uint8_t *>(rsdp))) return false;
    uint64_t image_start = reinterpret_cast<uint64_t>(loaded->ImageBase);
    if (!image_start || !within(image_start, loaded->ImageSize, uint64_t(1) << 39)) return false;
    if (!paging.direct_range(image_start, image_start + loaded->ImageSize, framebuffer, framebuffer_end)) return false;
    startup.image_start = page_down(image_start);
    startup.image_end = page_up(image_start + loaded->ImageSize);
    for (uint64_t p = startup.image_start; p < startup.image_end; p += page_size)
        if (!paging.map(p, p, 0, false)) return false;
    return true;
}

[[noreturn]] static void stop_after_exit_attempt()
{
    serial("GO-GO: ExitBootServices failed after an attempt; restart the machine.\r\n");
    for (;;) asm volatile("cli; hlt");
}

const char *boot()
{
    if (!video_ready()) return "No compatible 32-bit BGR GOP framebuffer.";
    const void *rsdp = acpi_root();
    if (!rsdp) return "ACPI RSDP is missing or has a bad checksum.";
    uint64_t cr4;
    asm volatile("mov %%cr4,%0" : "=r"(cr4));
    if (cr4 & (1 << 12)) return "The kernel requires four-level paging.";
    uint64_t apic = read_msr(0x1b);
    if (apic & (1 << 10)) return "The kernel requires xAPIC. Disable x2APIC in firmware.";
    if (!(apic & (1 << 11))) return "The local APIC is disabled.";
    uint32_t a, b, c, d;
    asm volatile("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0x80000001u), "c"(0));
    if (!(d & (1 << 20))) return "An x86-64 CPU with NX support is required.";

    File file;
    Executable elf{};
    if (const char *error = read_kernel(file, elf)) return error;
    Arena arena;
    auto *kernel = static_cast<uint8_t *>(arena.alloc(elf.end - elf.base));
    auto *data = static_cast<Data *>(arena.alloc(sizeof(Data)));
    auto *stack = static_cast<uint8_t *>(arena.alloc(128 * 1024));
    auto *root = static_cast<uint64_t *>(arena.alloc(page_size));
    if (!kernel || !data || !stack || !root) return "Could not allocate the kernel, stack or page tables.";

    for (unsigned p = 0; p < elf.header->phcount; p++) {
        const auto &segment = elf.segments[p];
        if (segment.type == 1 && segment.files)
            memcpy(kernel + segment.address - elf.base, static_cast<uint8_t *>(file.blob.data) + segment.offset,
                   static_cast<size_t>(segment.files));
    }
    uint64_t entry = elf.header->entry;
    init_data(*data, elf, reinterpret_cast<uint64_t>(kernel), rsdp);
    data->startup.stacks[0] = reinterpret_cast<uint64_t>(direct(stack + 128 * 1024));
    prepare_processors(arena, *data, rsdp, apic);
    if (const char *error = load_modules(arena, *data)) return error;
    if (!wire(elf, kernel, *data)) return "Kernel boot requests are missing or incompatible.";
    Paging paging{arena, root};
    if (!build_tables(paging, elf, reinterpret_cast<uint64_t>(kernel), data->startup, rsdp)) return "Could not build the kernel address space.";
    release(file.blob);

    Map map{};
    serial("GO-GO: entering x86-64 kernel\r\n");
    for (unsigned attempt = 0; attempt < 5; ++attempt) {
        if (!map.read() || !export_map(map, *data)) {
            if (!attempt) return "Could not prepare a usable UEFI memory map.";
            stop_after_exit_attempt();
        }
        EFI_STATUS status = services->ExitBootServices(image, map.key);
        if (status == EFI_SUCCESS)
            enter_kernel(reinterpret_cast<uint64_t>(root), data->startup.stacks[0], direct(data), entry);
        if (status != EFI_INVALID_PARAMETER) break;
    }
    stop_after_exit_attempt();
}

}

/*
 * ──────────────────────────────────────────────
 * End of file
 *
 * Developed by Danila_Dev13
 * SneakDeak Technologies, 2026
 * ──────────────────────────────────────────────
 */
