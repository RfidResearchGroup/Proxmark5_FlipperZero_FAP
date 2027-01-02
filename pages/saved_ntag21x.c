#include <dialogs/dialogs.h>
#include <furi.h>
#include <flipper_format/flipper_format.h>
#include <flipper_format/flipper_format_i.h>
#include <toolbox/stream/file_stream.h>
#include <proxmark5_icons.h>
#include <storage/storage.h>
#include <string.h>
#include "saved_ntag21x.h"

#define NTAG_DUMP_DIR APP_DATA_PATH("ntag21x")
#define DUMP_EXT      ".bin"

// Proxmark3 mfu_dump_t prefix, without page data.
typedef struct {
    uint8_t version[NTAG21X_VERSION_BYTES];
    uint8_t reserved[3];
    uint8_t last_page;
    uint8_t signature[32];
    uint8_t counter_tearing[3][4];
} MfuDumpHeader;

_Static_assert(sizeof(MfuDumpHeader) == 56, "Unexpected MFU dump header size");

static FuriString* ntag_dump_directory(Storage* storage) {
    FuriString* dir = furi_string_alloc_set(NTAG_DUMP_DIR);
    storage_common_resolve_path_and_ensure_app_directory(storage, dir);
    if(storage_simply_mkdir(storage, furi_string_get_cstr(dir))) return dir;
    furi_string_free(dir);
    return NULL;
}

static bool write_dump(
    Storage* storage,
    const char* path,
    const Ntag21xPages* pages,
    const Ntag21xModel* model) {
    MfuDumpHeader header = {.last_page = model->read_pages - 1U};
    memcpy(header.version, pages->version, sizeof(header.version));
    size_t size = model->read_pages * NTAG21X_PAGE_BYTES;
    File* file = storage_file_alloc(storage);
    bool saved = false;
    if(storage_file_open(file, path, FSAM_WRITE, FSOM_CREATE_NEW)) {
        bool written = storage_file_write(file, &header, sizeof(header)) == sizeof(header) &&
                       storage_file_write(file, pages->bytes, size) == size &&
                       storage_file_sync(file);
        saved = storage_file_close(file) && written;
        if(!saved) storage_common_remove(storage, path);
    }
    storage_file_free(file);
    return saved;
}

static bool read_dump(Storage* storage, const char* path, Ntag21xPages* pages) {
    File* file = storage_file_alloc(storage);
    MfuDumpHeader header;
    bool loaded = false;
    if(storage_file_open(file, path, FSAM_READ, FSOM_OPEN_EXISTING) &&
       storage_file_read(file, &header, sizeof(header)) == sizeof(header)) {
        const Ntag21xModel* model = ntag21x_model_for_version(header.version);
        unsigned page_count = header.last_page + 1U;
        if(model && (page_count == model->read_pages || page_count == model->total_pages) &&
           storage_file_size(file) == sizeof(header) + page_count * NTAG21X_PAGE_BYTES) {
            size_t size = model->read_pages * NTAG21X_PAGE_BYTES;
            memcpy(pages->version, header.version, sizeof(pages->version));
            loaded = storage_file_read(file, pages->bytes, size) == size &&
                     ntag21x_pages_valid(pages);
        }
    }
    storage_file_free(file);
    return loaded;
}

void saved_ntag21x_save(const Ntag21xPages* pages) {
    const Ntag21xModel* model = ntag21x_model_for_version(pages->version);
    Storage* storage = furi_record_open(RECORD_STORAGE);
    FuriString* dir = ntag_dump_directory(storage);
    bool saved = false;
    char filename[32 + sizeof(DUMP_EXT)];
    if(dir && model && ntag21x_pages_valid(pages)) {
        uint8_t uid[NTAG21X_UID_BYTES];
        ntag21x_pages_uid(pages, uid);
        char name[2 * NTAG21X_UID_BYTES + 1];
        snprintf(
            name,
            sizeof(name),
            "%02X%02X%02X%02X%02X%02X%02X",
            uid[0],
            uid[1],
            uid[2],
            uid[3],
            uid[4],
            uid[5],
            uid[6]);

        FuriString* available = furi_string_alloc();
        storage_get_next_filename(
            storage, furi_string_get_cstr(dir), name, DUMP_EXT, available, 32);
        snprintf(filename, sizeof(filename), "%s" DUMP_EXT, furi_string_get_cstr(available));
        furi_string_cat_printf(dir, "/%s", filename);
        saved = write_dump(storage, furi_string_get_cstr(dir), pages, model);
        furi_string_free(available);
    }
    if(dir) furi_string_free(dir);
    furi_record_close(RECORD_STORAGE);

    DialogsApp* dialogs = furi_record_open(RECORD_DIALOGS);
    if(saved) {
        DialogMessage* message = dialog_message_alloc();
        char header[24];
        snprintf(header, sizeof(header), "%s saved", model->name);
        dialog_message_set_header(message, header, 64, 17, AlignCenter, AlignCenter);
        char details[sizeof(filename) + sizeof("\nPages 0-225")];
        snprintf(details, sizeof(details), "%s\nPages 0-%u", filename, model->read_pages - 1U);
        dialog_message_set_text(message, details, 64, 37, AlignCenter, AlignCenter);
        dialog_message_set_buttons(message, NULL, "OK", NULL);
        dialog_message_show(dialogs, message);
        dialog_message_free(message);
    } else {
        dialog_message_show_storage_error(dialogs, "Cannot save NTAG dump");
    }
    furi_record_close(RECORD_DIALOGS);
}

static const char* read_native_pages(FlipperFormat* file, FuriString* value, Ntag21xPages* pages) {
    uint32_t version, total, read;
    uint8_t uid[NTAG21X_UID_BYTES];
    if(!flipper_format_read_header(file, value, &version)) return "Invalid NFC\nheader";
    if(!furi_string_equal(value, "Flipper NFC device") || version != 4)
        return "Need Flipper\nNFC v4";
    if(!flipper_format_read_string(file, "Device type", value)) return "Missing\ndevice type";
    if(!furi_string_equal(value, "NTAG/Ultralight")) return "Not an NTAG\nfile";
    if(!flipper_format_read_hex(file, "UID", uid, sizeof(uid)) ||
       !flipper_format_read_string(file, "NTAG/Ultralight type", value) ||
       !flipper_format_read_hex(file, "Mifare version", pages->version, sizeof(pages->version)))
        return "Invalid NTAG\nheader";

    const Ntag21xModel* model = ntag21x_model_for_version(pages->version);
    if(!model) return "Unsupported\nNTAG model";
    if(!furi_string_equal(value, model->name)) return "NTAG model\nmismatch";
    if(!flipper_format_read_uint32(file, "Pages total", &total, 1) ||
       !flipper_format_read_uint32(file, "Pages read", &read, 1))
        return "Missing\npage count";
    if(total != model->total_pages || read > total) return "Invalid\npage count";
    if(read < model->read_pages) return "Incomplete\nNTAG dump";
    for(unsigned page = 0; page < model->read_pages; page++) {
        char key[16];
        snprintf(key, sizeof(key), "Page %u", page);
        if(!flipper_format_read_hex(
               file, key, pages->bytes + page * NTAG21X_PAGE_BYTES, NTAG21X_PAGE_BYTES))
            return "Missing or\ninvalid page";
    }
    uint8_t memory_uid[NTAG21X_UID_BYTES];
    ntag21x_pages_uid(pages, memory_uid);
    if(!ntag21x_pages_valid(pages) || memcmp(uid, memory_uid, sizeof(uid)))
        return "Invalid NTAG\nUID";
    return NULL;
}

static const char* read_native(Storage* storage, const char* path, Ntag21xPages* pages) {
    FileInfo info;
    const char* error = "Cannot read\nNFC file";
    if(storage_common_stat(storage, path, &info) != FSE_OK) return error;
    if(info.size > 8192U) return "NFC file\ntoo large";

    FlipperFormat* file = flipper_format_file_alloc(storage);
    if(flipper_format_file_open_existing(file, path)) {
        FuriString* value = furi_string_alloc();
        const char* result = read_native_pages(file, value, pages);
        if(file_stream_get_error(flipper_format_get_raw_stream(file)) == FSE_OK) error = result;
        furi_string_free(value);
    }
    flipper_format_free(file);
    return error;
}

bool saved_ntag21x_browse(Ntag21xPages* pages, bool native) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    FuriString* dir = native ? furi_string_alloc_set(EXT_PATH("nfc")) :
                               ntag_dump_directory(storage);
    DialogsApp* dialogs = furi_record_open(RECORD_DIALOGS);
    bool loaded = false;
    if(dir) {
        DialogsFileBrowserOptions options;
        dialog_file_browser_set_basic_options(
            &options, native ? ".nfc" : DUMP_EXT, &I_pm5_tag_file_10px);
        options.base_path = furi_string_get_cstr(dir);
        options.hide_ext = true;

        FuriString* selected = furi_string_alloc();
        if(dialog_file_browser_show(dialogs, selected, dir, &options)) {
            const char* path = furi_string_get_cstr(selected);
            memset(pages, 0, sizeof(*pages));
            const char* error = native ? read_native(storage, path, pages) :
                                read_dump(storage, path, pages) ? NULL :
                                                                  "Invalid\nNTAG dump";
            loaded = !error;
            if(error) dialog_message_show_storage_error(dialogs, error);
        }
        furi_string_free(selected);
        furi_string_free(dir);
    } else {
        dialog_message_show_storage_error(dialogs, "Cannot open NTAG files");
    }
    furi_record_close(RECORD_DIALOGS);
    furi_record_close(RECORD_STORAGE);
    return loaded;
}
