#ifndef QEMU_PIM_H
#define QEMU_PIM_H

#include "qemu/osdep.h"
#include "qapi/error.h"
#include "hw/qdev-core.h"
#include "exec/memory.h"

#define PIM_REGION_START 0x800000000
#define PIM_REGION_SIZE 0x200000000 * 40
#define PIM_RANK_SIZE 0x200000000
#define PIM_RANK_STRIDE 1
#define PIM_RANK_COUNT 40

typedef DeviceClass PimClass;
typedef struct Pim Pim;

DeviceState* pim_create(void);

MemoryRegion* pim_get_root_region(Pim* pim);

size_t pim_get_size(void);

#endif
