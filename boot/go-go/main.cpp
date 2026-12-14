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

extern "C" void *memset(void *dst, int value, size_t count)
{
    auto *bytes = static_cast<volatile unsigned char *>(dst);
    for (size_t i = 0; i < count; i++) bytes[i] = static_cast<unsigned char>(value);
    return dst;
}

extern "C" void *memcpy(void *dst, const void *src, size_t count)
{
    auto *output = static_cast<unsigned char *>(dst);
    const auto *input = static_cast<const unsigned char *>(src);
    for (size_t i = 0; i < count; i++) output[i] = input[i];
    return dst;
}

namespace gogo {

EFI_SYSTEM_TABLE *system;
EFI_BOOT_SERVICES *services;
EFI_HANDLE image;
EFI_FILE_PROTOCOL *volume;
EFI_GRAPHICS_OUTPUT_PROTOCOL *graphics;
EFI_LOADED_IMAGE_PROTOCOL *loaded;
Config config;

static EFI_GUID loaded_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
static EFI_GUID fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
static EFI_GUID info_guid = EFI_FILE_INFO_ID;
static EFI_GUID graphics_guid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
static EFI_GUID acpi20_guid = ACPI_20_TABLE_GUID;
static EFI_GUID acpi_guid = ACPI_TABLE_GUID;
static EFI_GUID global_guid = EFI_GLOBAL_VARIABLE;

static void port_out(uint16_t port, uint8_t value)
{
    asm volatile("outb %0, %1" :: "a"(value), "Nd"(port));
}

static uint8_t port_in(uint16_t port)
{
    uint8_t value;
    asm volatile("inb %1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void serial_setup()
{
    port_out(0x3f9, 0);
    port_out(0x3fb, 0x80);
    port_out(0x3f8, 1);
    port_out(0x3f9, 0);
    port_out(0x3fb, 3);
    port_out(0x3fa, 0xc7);
    port_out(0x3fc, 3);
}

void serial(const char *text)
{
    for (; *text; ++text) {
        for (unsigned spin = 0; spin < 100000; spin++)
            if (port_in(0x3fd) & 0x20) break;
        port_out(0x3f8, static_cast<uint8_t>(*text));
    }
}

void decimal(char *out, uint64_t value)
{
    char reversed[21];
    unsigned count = 0;
    do {
        reversed[count++] = char('0' + value % 10);
        value /= 10;
    } while (value);
    while (count) *out++ = reversed[--count];
    *out = 0;
}

static bool equal(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return *a == *b;
}

static bool same_guid(const EFI_GUID &a, const EFI_GUID &b)
{
    const auto *left = reinterpret_cast<const uint8_t *>(&a);
    const auto *right = reinterpret_cast<const uint8_t *>(&b);
    for (unsigned i = 0; i < sizeof(EFI_GUID); i++)
        if (left[i] != right[i]) return false;
    return true;
}

EFI_STATUS read_file(const char *path, UINTN limit, Blob &file)
{
    file = {};
    if (!volume) return EFI_NOT_FOUND;
    CHAR16 name[128];
    unsigned n = 0;
    for (; path[n] && n < 127; n++)
        name[n] = path[n] == '/' ? '\\' : static_cast<CHAR16>(path[n]);
    if (path[n]) return EFI_INVALID_PARAMETER;
    name[n] = 0;
    EFI_FILE_PROTOCOL *handle;
    EFI_STATUS status = volume->Open(volume, &handle, name, EFI_FILE_MODE_READ, 0);
    if (EFI_ERROR(status)) return status;
    alignas(8) uint8_t info_buffer[1024];
    UINTN size = sizeof(info_buffer);
    status = handle->GetInfo(handle, &info_guid, &size, info_buffer);
    if (!EFI_ERROR(status)) {
        auto *info = reinterpret_cast<EFI_FILE_INFO *>(info_buffer);
        if ((info->Attribute & EFI_FILE_DIRECTORY) || info->FileSize > limit)
            status = EFI_BAD_BUFFER_SIZE;
        else {
            file.size = static_cast<UINTN>(info->FileSize);
            status = services->AllocatePool(EfiLoaderData, file.size + 1, &file.data);
            if (!EFI_ERROR(status)) {
                size = file.size;
                status = handle->Read(handle, &size, file.data);
                if (!EFI_ERROR(status) && size != file.size) status = EFI_DEVICE_ERROR;
                static_cast<char *>(file.data)[file.size] = 0;
            } else file = {};
        }
    }
    handle->Close(handle);
    if (EFI_ERROR(status)) release(file);
    return status;
}

void release(Blob &file)
{
    if (file.data) services->FreePool(file.data);
    file = {};
}

const char *file_error(EFI_STATUS status, bool kernel)
{
    if (status == EFI_NOT_FOUND) return kernel ? "Kernel file not found." : "A configured module was not found.";
    if (status == EFI_BAD_BUFFER_SIZE) return kernel ? "Kernel file is too large." : "A configured module is too large.";
    if (status == EFI_OUT_OF_RESOURCES) return "Out of memory while reading the boot volume.";
    return kernel ? "Could not read the kernel file." : "Could not read a configured module.";
}

static bool copy_value(char *out, unsigned capacity, const char *value, bool path)
{
    if (path && *value != '/' && *value != '\\') return false;
    unsigned i = 0;
    for (; value[i]; i++) {
        unsigned char c = value[i];
        if (i + 1 >= capacity || c < 32 || c > 126) return false;
        out[i] = static_cast<char>(c);
    }
    out[i] = 0;
    return true;
}

static bool number(const char *&value, unsigned max, unsigned &result)
{
    if (*value < '0' || *value > '9') return false;
    unsigned n = 0;
    while (*value >= '0' && *value <= '9') {
        n = n * 10 + static_cast<unsigned>(*value++ - '0');
        if (n > max) return false;
    }
    result = n;
    return true;
}

static char *trim(char *line)
{
    while (*line == ' ' || *line == '\t') ++line;
    char *end = line;
    while (*end) ++end;
    while (end > line && (end[-1] == '\r' || end[-1] == ' ' || end[-1] == '\t')) --end;
    *end = 0;
    return line;
}

static bool set_option(char *key, const char *value)
{
    if (equal(key, "kernel")) return copy_value(config.kernel, sizeof(config.kernel), value, true);
    if (equal(key, "cmdline")) return copy_value(config.command, sizeof(config.command), value, false);
    if (equal(key, "module")) {
        if (config.count == max_modules || !copy_value(config.modules[config.count],
                                                      sizeof(config.modules[0]), value, true)) return false;
        config.count++;
        return true;
    }
    if (equal(key, "timeout")) return number(value, 60, config.seconds) && !*value;
    if (equal(key, "kernel_crc32")) {
        uint32_t crc = 0;
        for (unsigned i = 0; i < 8; i++) {
            char c = *value++;
            unsigned digit;
            if (c >= '0' && c <= '9') digit = static_cast<unsigned>(c - '0');
            else if (c >= 'a' && c <= 'f') digit = static_cast<unsigned>(c - 'a') + 10;
            else if (c >= 'A' && c <= 'F') digit = static_cast<unsigned>(c - 'A') + 10;
            else return false;
            crc = (crc << 4) | digit;
        }
        if (*value) return false;
        config.kernel_crc = crc;
        config.check_crc = true;
        return true;
    }
    if (equal(key, "resolution")) {
        unsigned w, h;
        if (!number(value, 8192, w) || *value++ != 'x' ||
            !number(value, 8192, h) || *value || w < 640 || h < 480) return false;
        config.width = w;
        config.height = h;
        return true;
    }
    return false;
}

static const char *load_config()
{
    Blob data;
    EFI_STATUS status = read_file("/go-go.conf", 4096, data);
    if (status == EFI_NOT_FOUND) return nullptr;
    if (EFI_ERROR(status)) return "Could not read go-go.conf. Using defaults; auto boot stopped.";
    bool valid = true;
    auto *next = static_cast<char *>(data.data);
    char *limit = next + data.size;
    while (next < limit) {
        char *line = next;
        while (next < limit && *next && *next != '\n') ++next;
        if (next < limit && *next == 0) { valid = false; break; }
        *next++ = 0;
        line = trim(line);
        if (!*line || *line == '#') continue;
        char *separator = line;
        while (*separator && *separator != '=') ++separator;
        if (!*separator) { valid = false; break; }
        *separator++ = 0;
        if (!set_option(trim(line), trim(separator))) { valid = false; break; }
    }
    release(data);
    if (valid) return nullptr;
    config = Config{};
    return "Invalid go-go.conf. Using defaults; auto boot stopped.";
}

static bool checksum(const uint8_t *data, unsigned size)
{
    uint8_t sum = 0;
    for (unsigned i = 0; i < size; i++) sum = static_cast<uint8_t>(sum + data[i]);
    return sum == 0;
}

const void *acpi_root()
{
    const uint8_t *legacy = nullptr;
    for (UINTN i = 0; i < system->NumberOfTableEntries; i++) {
        const auto &table = system->ConfigurationTable[i];
        bool extended = same_guid(table.VendorGuid, acpi20_guid);
        if (!extended && !same_guid(table.VendorGuid, acpi_guid)) continue;
        auto *p = static_cast<const uint8_t *>(table.VendorTable);
        if (!p || p[0] != 'R' || p[1] != 'S' || p[2] != 'D' || p[3] != ' ' ||
            p[4] != 'P' || p[5] != 'T' || p[6] != 'R' || p[7] != ' ' || !checksum(p, 20)) continue;
        if (extended) {
            uint32_t length = p[20] | uint32_t(p[21]) << 8 | uint32_t(p[22]) << 16 | uint32_t(p[23]) << 24;
            if (p[15] >= 2 && length >= 36 && length <= 4096 && checksum(p, length)) return p;
        } else legacy = p;
    }
    return legacy;
}

bool compatible_mode(const EFI_GRAPHICS_OUTPUT_MODE_INFORMATION &info)
{
    if (info.HorizontalResolution < 640 || info.VerticalResolution < 480 ||
        info.HorizontalResolution > 8192 || info.VerticalResolution > 8192 ||
        info.PixelsPerScanLine < info.HorizontalResolution) return false;
    return info.PixelFormat == PixelBlueGreenRedReserved8BitPerColor ||
        (info.PixelFormat == PixelBitMask && info.PixelInformation.RedMask == 0xff0000 &&
         info.PixelInformation.GreenMask == 0xff00 && info.PixelInformation.BlueMask == 0xff);
}

void mode_setup()
{
    if (EFI_ERROR(services->LocateProtocol(&graphics_guid, nullptr, reinterpret_cast<void **>(&graphics))) ||
        !graphics || !graphics->Mode) return;
    UINT32 best = graphics->Mode->Mode;
    uint64_t best_distance = ~uint64_t(0);
    for (UINT32 index = 0; index < graphics->Mode->MaxMode; ++index) {
        EFI_GRAPHICS_OUTPUT_MODE_INFORMATION *info = nullptr;
        UINTN size = 0;
        if (EFI_ERROR(graphics->QueryMode(graphics, index, &size, &info)) || !info) continue;
        if (compatible_mode(*info)) {
            uint64_t w = info->HorizontalResolution, h = info->VerticalResolution;
            uint64_t delta = (w > config.width ? w - config.width : config.width - w) +
                             (h > config.height ? h - config.height : config.height - h);
            if (delta < best_distance) { best_distance = delta; best = index; }
        }
        services->FreePool(info);
    }
    if (best_distance != ~uint64_t(0) && best != graphics->Mode->Mode)
        graphics->SetMode(graphics, best);
}

bool firmware_settings(bool request)
{
    auto *runtime = system->RuntimeServices;
    uint64_t flags = 0;
    UINTN length = sizeof(flags);
    if (EFI_ERROR(runtime->GetVariable(reinterpret_cast<CHAR16 *>(const_cast<wchar_t *>(L"OsIndicationsSupported")), &global_guid,
                                       nullptr, &length, &flags)) || !(flags & EFI_OS_INDICATIONS_BOOT_TO_FW_UI))
        return false;
    if (!request) return true;
    flags = 0;
    length = sizeof(flags);
    const auto *name = L"OsIndications";
    auto *variable = reinterpret_cast<CHAR16 *>(const_cast<wchar_t *>(name));
    EFI_STATUS status = runtime->GetVariable(variable, &global_guid, nullptr, &length, &flags);
    if (status != EFI_NOT_FOUND && EFI_ERROR(status)) return false;
    flags |= EFI_OS_INDICATIONS_BOOT_TO_FW_UI;
    UINT32 attributes = EFI_VARIABLE_NON_VOLATILE | EFI_VARIABLE_BOOTSERVICE_ACCESS | EFI_VARIABLE_RUNTIME_ACCESS;
    if (EFI_ERROR(runtime->SetVariable(variable, &global_guid, attributes, sizeof(flags), &flags))) return false;
    runtime->ResetSystem(EfiResetCold, EFI_SUCCESS, 0, nullptr);
    return false;
}

}

extern "C" EFI_STATUS EFIAPI efi_main(EFI_HANDLE handle, EFI_SYSTEM_TABLE *table)
{
    using namespace gogo;
    gogo::system = table;
    services = table->BootServices;
    image = handle;
    serial_setup();
    serial("GO-GO: EFI entry\r\n");
    services->SetWatchdogTimer(0, 0, 0, nullptr);
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *filesystem = nullptr;
    if (!EFI_ERROR(services->HandleProtocol(handle, &loaded_guid, reinterpret_cast<void **>(&loaded))) &&
        !EFI_ERROR(services->HandleProtocol(loaded->DeviceHandle, &fs_guid, reinterpret_cast<void **>(&filesystem))))
        filesystem->OpenVolume(filesystem, &volume);
    const char *message = load_config();
    mode_setup();
    bool automatic = !message && volume;
    if (!volume) message = "Could not open the UEFI boot volume.";
    for (;;) {
        unsigned action = choose(message, automatic);
        automatic = false;
        if (action == 0) message = boot();
        else if (action == 1) message = "Recovery is disabled in this build.";
        else if (action == 2) message = diagnose();
        else if (action == 3) {
            if (!firmware_settings(true)) message = "UEFI setup is unavailable or the firmware rejected the request.";
        } else {
            if (volume) volume->Close(volume);
            return EFI_ABORTED;
        }
        if (message) {
            serial("GO-GO: "); serial(message); serial("\r\n");
        }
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
