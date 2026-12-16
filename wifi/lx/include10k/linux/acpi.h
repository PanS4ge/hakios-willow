/* ACPI, which this phone has not: what mac.c asks of it (a country code on PCI boards) is answered "no". */
#ifndef _LX_LINUX_ACPI_H
#define _LX_LINUX_ACPI_H

#include <linux/types.h>
#include <linux/device.h>

typedef void *acpi_handle;
typedef u32 acpi_status;
typedef char *acpi_string;

#define ACPI_TYPE_INTEGER	1
#define ACPI_TYPE_PACKAGE	4
#define ACPI_ALLOCATE_BUFFER	((size_t)-1)
#define ACPI_FAILURE(status)	((status) != 0)

union acpi_object {
	u32 type;
	struct {
		u32 type;
		u64 value;
	} integer;
	struct {
		u32 type;
		u32 count;
		union acpi_object *elements;
	} package;
};

struct acpi_buffer {
	size_t length;
	void *pointer;
};

#undef ACPI_HANDLE
#define ACPI_HANDLE(dev)	((acpi_handle)NULL)
static inline acpi_status acpi_get_handle(acpi_handle parent, acpi_string name, acpi_handle *out) { return (1); }
static inline acpi_status acpi_evaluate_object(acpi_handle h, acpi_string p, void *a, struct acpi_buffer *out) { return (1); }

#endif
