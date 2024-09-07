#ifndef QEMU_PIM_H
#define QEMU_PIM_H

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/qdev-core.h"
#include "exec/memory.h"

typedef DeviceClass PimClass;
typedef struct Pim Pim;

DeviceState* pim_create(void);

MemoryRegion* pim_get_root_region(Pim* pim);

size_t pim_get_size(void);

#endif
