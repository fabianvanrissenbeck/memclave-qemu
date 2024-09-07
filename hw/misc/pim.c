#include "pim.h"

#define TYPE_PIM "pim"

struct Pim {
    DeviceState parent;
    MemoryRegion iomem;
};

static uint64_t pim_iomem_read(void* pim, hwaddr addr, unsigned sz) {
    if (addr == 0) {
        return 0xDEADBEEF;
    } else {
        return 0;
    }
}

static void pim_instance_init(Object* obj) {
    static const MemoryRegionOps ops = {
        .read = pim_iomem_read,
        .endianness = DEVICE_NATIVE_ENDIAN,
    };

    Pim* pim = (Pim*) obj;
    memory_region_init_io(&pim->iomem, obj, &ops, pim, TYPE_PIM, 4096);
}

static void pim_register_types(void) {
    static const TypeInfo device_info = {
        .name = TYPE_PIM,
        .parent = TYPE_DEVICE,
        .instance_size = sizeof(Pim),
        .instance_init = pim_instance_init
    };

    type_register_static(&device_info);
}

type_init(pim_register_types);

DeviceState* pim_create(void) {
    DeviceState* dev = qdev_new(TYPE_PIM);
    return dev;
}

MemoryRegion* pim_get_root_region(Pim* pim) {
    return &pim->iomem;
}
