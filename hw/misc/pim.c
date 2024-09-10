#include "pim.h"

#define TYPE_PIM "pim"
#define TYPE_PIM_RANK "pim-rank"

struct Pim {
    DeviceState parent;
    MemoryRegion root;
};

typedef struct PimRank PimRank;
struct PimRank {
    DeviceState parent;
    MemoryRegion rank;
    MemoryRegion virt_rank;
    MemoryRegion virt_ci;
    MemoryRegion alias[512]; // there should be 1024 chunks, so 512 seperate aliases
};

static uint64_t pim_rank_ci_read(void* rank_ptr, hwaddr addr, unsigned sz) {
    return 0xDEADBEEF;
}

static void pim_rank_ci_write(void* rank_ptr, hwaddr addr, uint64_t data, unsigned sz) {

}

static void pim_rank_instance_init(Object* obj) {
    static const MemoryRegionOps ops = {
        .read = pim_rank_ci_read,
        .write = pim_rank_ci_write,
        .endianness = DEVICE_HOST_ENDIAN,
    };

    PimRank* rank = (PimRank*) obj;

    // should be moved to realize
#if 1
    int fd = open("/dev/dax0.0", O_RDWR, 0);
    assert(fd >= 0);

    memory_region_init_ram_from_fd(&rank->rank, obj, TYPE_PIM_RANK, 0x20000, RAM_SHARED, fd, 0, NULL);
#else
    memory_region_init_ram(&rank->rank, obj, TYPE_PIM_RANK, 0x200000000, NULL);
#endif
    memory_region_init(&rank->virt_rank, obj, TYPE_PIM_RANK, 0x200000000);
    memory_region_init_io(&rank->virt_ci, obj, &ops, rank, TYPE_PIM_RANK, 0x20000);
    memory_region_add_subregion(&rank->virt_rank, 0x20000, &rank->virt_ci);

    for (int i = 0; i < 512; ++i) {
        memory_region_init_alias(&rank->alias[i], obj, TYPE_PIM_RANK, &rank->rank, i * 0x40000, 0x20000);
        memory_region_add_subregion(&rank->virt_rank, i * 0x40000, &rank->alias[i]);
    }
}

static void pim_rank_register_types(void) {
    static const TypeInfo device_info = {
        .name = TYPE_PIM_RANK,
        .parent = TYPE_DEVICE,
        .instance_size = sizeof(PimRank),
        .instance_init = pim_rank_instance_init
    };

    type_register_static(&device_info);
}

type_init(pim_rank_register_types);

static void pim_instance_init(Object* obj) {
    Pim* pim = (Pim*) obj;
    PimRank* rank = (PimRank*) qdev_new(TYPE_PIM_RANK);

    memory_region_init(&pim->root, obj, "pim-root-region", pim_get_size());
    memory_region_add_subregion(&pim->root, 0, &rank->virt_rank);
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
    return &pim->root;
}

size_t pim_get_size(void) {
    return 0x200000000 * 40; // 8 GiB * 40 ranks
}
