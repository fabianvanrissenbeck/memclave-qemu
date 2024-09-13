#include "pim.h"
#include "common/include/vci-msg.h"

#include <sys/un.h>
#include <sys/mman.h>
#include <sys/socket.h>

#include "qemu/error-report.h"

#define TYPE_PIM "pim"
#define TYPE_PIM_RANK "pim-rank"

struct Pim {
    DeviceState parent;
    MemoryRegion root;
};

typedef struct PimRank PimRank;
typedef struct PimRankClass PimRankClass;

struct PimRank {
    DeviceState parent;
    int vci_sock;
    uint64_t vci_buf;
    MemoryRegion rank;
    MemoryRegion virt_rank;
    MemoryRegion virt_ci;
    MemoryRegion alias[512]; // there should be 1024 chunks, so 512 seperate aliases
};

struct PimRankClass {
    DeviceClass parent;
};

static void send_vci_message(PimRank* rank, vci_msg msg) {
    struct sockaddr_un addr = {
        .sun_family = AF_UNIX,
        .sun_path = VCI_SOCKET_NAME
    };

    if (sendto(rank->vci_sock, &msg, sizeof(msg), 0, (void*) &addr, sizeof(addr)) != sizeof(msg)) {
        error_report("cannot transmit vci message: %s\n", strerror(errno));
    }
}

static vci_msg recv_vci_message(PimRank* rank, bool* out_blocked) {
    struct sockaddr_un addr = {
        .sun_family = AF_UNIX,
        .sun_path = VCI_SOCKET_NAME
    };

    vci_msg msg;
    socklen_t addr_sz = sizeof(addr);

    if (recvfrom(rank->vci_sock, &msg, sizeof(msg), 0, (void*) &addr, &addr_sz) != sizeof(msg)) {
        if (errno == EWOULDBLOCK || errno == EAGAIN) {
            *out_blocked = true;
            return (vci_msg) { 0 };
        } else {
            error_report("cannot receive vci message: %s\n", strerror(errno));
        }
    }

    *out_blocked = false;
    return msg;
}

static uint64_t pim_rank_ci_read(void* rank_ptr, hwaddr addr, unsigned sz) {
    PimRank* rank = rank_ptr;

    if (addr != 0x0) {
        return 0xDEADBEEF;
    }

    vci_msg msg;
    bool blocked;

    msg = recv_vci_message(rank, &blocked);

    if (!blocked) {
        _Static_assert(sizeof(rank->vci_buf) == sizeof(msg), "cannot memcpy values of different sizes");
        memcpy(&rank->vci_buf, &msg, sizeof(msg));
    }

    return rank->vci_buf;
}

static void pim_rank_ci_write(void* rank_ptr, hwaddr addr, uint64_t data, unsigned sz) {
    PimRank* rank = rank_ptr;

    if (addr != 0x0) {
        return;
    }

    vci_msg msg;

    _Static_assert(sizeof(rank->vci_buf) == sizeof(msg), "cannot memcpy values of different sizes");
    memcpy(&msg, &data, sizeof(data));

    rank->vci_buf = data;
    send_vci_message(rank, msg);
}

static void pim_rank_instance_init(Object* obj) {
    static const MemoryRegionOps ops = {
        .read = pim_rank_ci_read,
        .write = pim_rank_ci_write,
        .endianness = DEVICE_HOST_ENDIAN,
        .valid = {
            .max_access_size = 8,
            .min_access_size = 8,
            .unaligned = false
        },
        .impl = {
            .max_access_size = 8,
            .min_access_size = 8,
            .unaligned = false
        }
    };

    PimRank* rank = (PimRank*) obj;

    memory_region_init(&rank->virt_rank, obj, TYPE_PIM_RANK, 0x200000000);
    memory_region_init_io(&rank->virt_ci, obj, &ops, rank, TYPE_PIM_RANK, 0x20000);
    memory_region_add_subregion(&rank->virt_rank, 0x20000, &rank->virt_ci);
}

static void pim_rank_realize(DeviceState* dev, Error** errp) {
    PimRank* rank = (PimRank*) dev;
    rank->vci_sock = socket(AF_UNIX, SOCK_DGRAM, 0);

    if (rank->vci_sock < 0) {
        error_setg(errp, "cannot create unix socket: %s", strerror(errno));
        return;
    }

    struct sockaddr_un addr = {
        .sun_family = AF_UNIX,
        .sun_path = VCI_SOCKET_NAME ".client"
    };

    if (unlink(addr.sun_path) < 0 && errno != ENOENT) {
        error_setg(errp, "cannot cleanup old socket: %s", strerror(errno));
        return;
    }

    if (bind(rank->vci_sock, (void*) &addr, sizeof(addr)) < 0) {
        error_setg(errp, "cannot bind to address: %s", strerror(errno));
        return;
    }

    if (fcntl(rank->vci_sock, F_SETFL, O_NONBLOCK) < 0) {
        error_setg(errp, "cannot mark socket as nonblocking: %s", strerror(errno));
        return;
    }

    int fd = open("/dev/dax0.0", O_RDWR, 0);

    if (fd < 0) {
        error_setg(errp, "cannot open /dev/dax0.0: %s", strerror(errno));
        return;
    }

    void* rank_ptr = mmap(NULL, 0x200000000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);

    if (rank_ptr == NULL) {
        error_setg(errp, "cannot mmap /dev/dax0.0: %s", strerror(errno));
        return;
    }

    Error* err = NULL;
    memory_region_init_ram_ptr(&rank->rank, OBJECT(dev), TYPE_PIM_RANK, 0x200000000, rank_ptr);

    if (err) {
        close(fd);

        *errp = err;
        return;
    }

    for (int i = 0; i < 512; ++i) {
        memory_region_init_alias(&rank->alias[i], OBJECT(dev), TYPE_PIM_RANK, &rank->rank, i * 0x40000, 0x20000);
        memory_region_add_subregion(&rank->virt_rank, i * 0x40000, &rank->alias[i]);
    }
}

static void pim_rank_unrealize(DeviceState* dev) {
    /* TODO: Proper cleanup of rank */
    PimRank* rank = (PimRank*) dev;
    close(rank->vci_sock);
}

static void pim_rank_class_init(ObjectClass* class, void* data) {
    DEVICE_CLASS(class)->realize = pim_rank_realize;
    DEVICE_CLASS(class)->unrealize = pim_rank_unrealize;
}

static void pim_rank_register_types(void) {
    static const TypeInfo device_info = {
        .name = TYPE_PIM_RANK,
        .parent = TYPE_DEVICE,
        .instance_size = sizeof(PimRank),
        .instance_init = pim_rank_instance_init,
        .class_size = sizeof(PimRankClass),
        .class_init = pim_rank_class_init,
    };

    type_register_static(&device_info);
}

type_init(pim_rank_register_types);

static void pim_instance_init(Object* obj) {
    Pim* pim = (Pim*) obj;
    PimRank* rank = (PimRank*) qdev_new(TYPE_PIM_RANK);

    qdev_realize(DEVICE(rank), NULL, NULL);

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
