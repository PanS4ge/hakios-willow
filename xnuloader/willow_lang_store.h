/*
 * willow: the boot menu's language kept between starts, in \EFI\BOOT\willow-lang.txt on the
 * partition the loader was loaded from (the phone's /cache, vfat: UEFI's FAT driver writes it).
 * "pl" in it: Polish; anything else, or no file: English. Written only when the language is
 * changed in the menu, always three bytes ("en\n" or "pl\n"), so nothing is left behind of an
 * older, longer content.
 */
#ifndef WILLOW_LANG_STORE_H
#define WILLOW_LANG_STORE_H

#include "efi.h"
#include "willow_lang.h"

#define WILLOW_LOADED_IMAGE_GUID { 0x5b1b31a1, 0x9562, 0x11d2, { 0x8e, 0x3f, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } }
#define WILLOW_SIMPLE_FS_GUID    { 0x964e5b22, 0x6459, 0x11d2, { 0x8e, 0x39, 0x00, 0xa0, 0xc9, 0x69, 0x72, 0x3b } }

#define WILLOW_FILE_READ         0x1ULL
#define WILLOW_FILE_WRITE        0x2ULL
#define WILLOW_FILE_CREATE       0x8000000000000000ULL

typedef struct willow_file willow_file;
struct willow_file {
	uint64_t revision;
	efi_status (EFIAPI *open)(willow_file *self, willow_file **out, char16 *name, uint64_t mode, uint64_t attributes);
	efi_status (EFIAPI *close)(willow_file *self);
	efi_status (EFIAPI *remove)(willow_file *self);
	efi_status (EFIAPI *read)(willow_file *self, uint64_t *size, void *buffer);
	efi_status (EFIAPI *write)(willow_file *self, uint64_t *size, const void *buffer);
	efi_status (EFIAPI *get_position)(willow_file *self, uint64_t *position);
	efi_status (EFIAPI *set_position)(willow_file *self, uint64_t position);
	void *get_info, *set_info;
	efi_status (EFIAPI *flush)(willow_file *self);
};

typedef struct willow_simple_fs {
	uint64_t revision;
	efi_status (EFIAPI *open_volume)(struct willow_simple_fs *self, willow_file **root);
} willow_simple_fs;

typedef struct {
	uint32_t revision;
	efi_handle parent;
	void *system_table;
	efi_handle device;              /* the partition the loader came from */
} willow_loaded_image;

static char16 willow_lang_path[] = { '\\', 'E', 'F', 'I', '\\', 'B', 'O', 'O', 'T', '\\', 'w', 'i', 'l', 'l', 'o', 'w',
	'-', 'l', 'a', 'n', 'g', '.', 't', 'x', 't', 0 };

/* The root of the loader's own partition, or NULL. */
static willow_file *
willow_lang_root(void)
{
	static const efi_guid image_guid = WILLOW_LOADED_IMAGE_GUID, fs_guid = WILLOW_SIMPLE_FS_GUID;
	willow_loaded_image *image = NULL;
	willow_simple_fs *fs = NULL;
	willow_file *root = NULL;

	if (BS == NULL || BS->handle_protocol(IMAGE, &image_guid, (void **)&image) != 0 || image == NULL ||
	    image->device == NULL) {
		return NULL;
	}
	if (BS->handle_protocol(image->device, &fs_guid, (void **)&fs) != 0 || fs == NULL || fs->open_volume == NULL ||
	    fs->open_volume(fs, &root) != 0) {
		return NULL;
	}
	return root;
}

static void
willow_lang_load(void)
{
	willow_file *root = willow_lang_root(), *file = NULL;
	char text[8] = { 0 };
	uint64_t size = sizeof(text) - 1;

	if (root == NULL) {
		print("language: English (no file system next to the loader)\n");
		return;
	}
	if (root->open(root, &file, willow_lang_path, WILLOW_FILE_READ, 0) == 0 && file != NULL) {
		if (file->read(file, &size, text) == 0 && size >= 2 && text[0] == 'p' && text[1] == 'l') {
			willow_lang = WILLOW_LANG_PL;
		}
		file->close(file);
	}
	root->close(root);
	print("language: %s\n", willow_lang == WILLOW_LANG_PL ? "Polish (willow-lang.txt)" : "English");
}

static void
willow_lang_save(void)
{
	willow_file *root = willow_lang_root(), *file = NULL;
	const char *text = willow_lang == WILLOW_LANG_PL ? "pl\n" : "en\n";
	uint64_t size = 3;
	efi_status status = 1;

	if (root == NULL) {
		print("language: not kept (no file system next to the loader)\n");
		return;
	}
	if (root->open(root, &file, willow_lang_path, WILLOW_FILE_READ | WILLOW_FILE_WRITE | WILLOW_FILE_CREATE, 0) == 0 &&
	    file != NULL) {
		file->set_position(file, 0);
		status = file->write(file, &size, text);
		if (file->flush != NULL) {
			file->flush(file);
		}
		file->close(file);
	}
	root->close(root);
	print("language: %s %s\n", willow_lang == WILLOW_LANG_PL ? "Polish" : "English",
	    status == 0 ? "kept in willow-lang.txt" : "NOT KEPT (the file could not be written)");
}

#endif /* WILLOW_LANG_STORE_H */
