#include "pim.h"
#include "common/include/common/vci-msg.h"

#include <stdio.h>
#include <unistd.h>

#include <sys/un.h>
#include <sys/mman.h>
#include <sys/socket.h>

#include "qemu/error-report.h"

#ifndef PIM_ENABLE_CI_LOGGING
#define PIM_ENABLE_CI_LOGGING 0
#endif

#ifndef PIM_ENABLE_RW_LOGGING
#define PIM_ENABLE_RW_LOGGING 0
#endif

#define TYPE_PIM "pim"
#define TYPE_PIM_RANK "pim-rank"

typedef struct PimRank PimRank;
typedef struct PimRankClass PimRankClass;

struct PimRank {
    DeviceState parent;
    unsigned rank_nr;

    int vci_sock;
    uint64_t vci_buf;

    MemoryRegion rank;
    MemoryRegion virt_rank;
    MemoryRegion virt_ci;
    MemoryRegion below_ci_alias;
    MemoryRegion above_ci_alias;
};

struct Pim {
    DeviceState parent;
    MemoryRegion root;
    PimRank* ranks[PIM_RANK_COUNT];
};

struct PimRankClass {
    DeviceClass parent;
};

static int init_unix_socket(int for_rank) {
    struct sockaddr_un addr = {
        .sun_family = AF_UNIX
    };

    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s.%d", VCI_SOCKET_NAME, for_rank);

    int res = socket(AF_UNIX, SOCK_DGRAM, 0);

    if (res < 0) {
        error_report("cannot open unix socket: %s\n", strerror(errno));
        goto error;
    }

    if (unlink(addr.sun_path) < 0 && errno != ENOENT) {
        error_report("cannot clear address name: %s\n", strerror(errno));
        goto error;
    }

    if (bind(res, (void*) &addr, sizeof(addr)) < 0) {
        error_report("cannot bind socket to address: %s\n", strerror(errno));
        goto error;
    }

    if (fcntl(res, F_SETFL, O_NONBLOCK) < 0) {
        error_report("cannot mark socket as nonblocking: %s", strerror(errno));
        goto error;
    }

    return res;

error:
    if (res >= 0) { close(res); }
    return -1;
}

static int send_vci_message(int sock, vci_msg msg) {
    struct sockaddr_un addr = {
        .sun_family = AF_UNIX,
        .sun_path = VCI_SOCKET_NAME
    };

    if (sendto(sock, &msg, sizeof(msg), 0, (void*) &addr, sizeof(addr)) != sizeof(msg)) {
        error_report("cannot transmit vci message: %s\n", strerror(errno));
        return -1;
    }

#if PIM_ENABLE_CI_LOGGING
    char buf[120];
    vci_msg_to_string(msg, buf);

    printf("[SEND %s] %s\n", addr.sun_path, buf);
#endif
    return 0;
}

static vci_msg recv_vci_message(int sock, bool* out_blocked) {
    struct sockaddr_un addr = { .sun_family = AF_UNIX, .sun_path = VCI_SOCKET_NAME };
    socklen_t addr_sz = sizeof(addr);
    vci_msg res = { .type = VCI_SYS_ERR };
    bool has_res = false;
    bool blocked = false;

    do {
        vci_msg msg;
        int err = recvfrom(sock, &msg, sizeof(msg), 0, (void*) &addr, &addr_sz);

        if (err == sizeof(msg)) {
            res = msg;
            has_res = true;

#if PIM_ENABLE_CI_LOGGING
            if (has_res) {
                char buf[120];
                vci_msg_to_string(res, buf);

                printf("[RECV %s] %s\n", addr.sun_path, buf);
            }
#endif
        } else {
            if (errno == EWOULDBLOCK || errno == EAGAIN) {
                blocked = true;
            } else {
                *out_blocked = false;

                error_report("cannot receive vci message: %s\n", strerror(errno));
                return (vci_msg) { .type = VCI_SYS_ERR };
            }
        }
    } while (!blocked);



    *out_blocked = !has_res;
    return res;
}

/**
 * @brief scan for all active ranks
 * @returns a bitmap where bit n implies that rank n is active or UINT64_MAX on failure
*/
static uint64_t discover_active_ranks(void) {
    int sock;

    if ((sock = init_unix_socket(40)) < 0) {
        return UINT64_MAX;
    }

    uint64_t res = 0;

    for (int i = 0; i < PIM_RANK_COUNT; ++i) {
        vci_msg msg = { .type = VCI_PRESENT, .rank_nr = i };
        send_vci_message(sock, msg);

        bool blocked;

        do {
            blocked = true;
            msg = recv_vci_message(sock, &blocked);
        } while (blocked);

        if (msg.type == VCI_SYS_ERR || msg.type == VCI_MSG_ERR) {
            close(sock);
            return UINT64_MAX;
        }

        if (msg.type == VCI_IS_PRESENT) {
            res |= 1llu << msg.rank_nr;
        }
    }

    close(sock);
    return res;
}

static uint64_t pim_rank_ci_read(void* rank_ptr, hwaddr addr, unsigned sz) {
    PimRank* rank = rank_ptr;

    if (addr != 0x0) {
#if PIM_ENABLE_RW_LOGGING
        printf("[READ %012lx] %016lx\n", addr, 0xDEADBEEFlu);
#endif
        return 0xDEADBEEF;
    }

    vci_msg msg;
    bool blocked;

    msg = recv_vci_message(rank->vci_sock, &blocked);

    if (!blocked && msg.type >= VCI_OK) {
        rank->vci_buf = vci_msg_to_qword(msg);
    }

#if PIM_ENABLE_RW_LOGGING
    printf("[READ %012lx] %016lx\n", addr, rank->vci_buf);
#endif

    return rank->vci_buf;
}

static void pim_rank_ci_write(void* rank_ptr, hwaddr addr, uint64_t data, unsigned sz) {
    PimRank* rank = rank_ptr;

#if PIM_ENABLE_RW_LOGGING
        printf("[WRTE %012lx] %016lx\n", addr, data);
#endif

    if (addr != 0x0) {
        return;
    }

    vci_msg msg = vci_msg_from_qword(data);
    msg.rank_nr = rank->rank_nr;

    rank->vci_buf = data;
    send_vci_message(rank->vci_sock, msg);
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

    memory_region_init(&rank->virt_rank, obj, TYPE_PIM_RANK, PIM_RANK_SIZE);
    memory_region_init_io(&rank->virt_ci, obj, &ops, rank, TYPE_PIM_RANK, 0x20000);
    memory_region_add_subregion(&rank->virt_rank, 0x20000, &rank->virt_ci);
}

static void pim_rank_realize(DeviceState* dev, Error** errp) {
    PimRank* rank = (PimRank*) dev;
    rank->vci_sock = init_unix_socket(rank->rank_nr);

    if (rank->vci_sock < 0) {
        error_setg(errp, "cannot create unix socket");
        return;
    }

    char dax_path[64];
    snprintf(dax_path, sizeof(dax_path), "/dev/dax%u.%u", rank->rank_nr, rank->rank_nr);

    int fd = open(dax_path, O_RDWR, 0);

    if (fd < 0) {
        error_setg(errp, "cannot open %s: %s", dax_path, strerror(errno));

        close(rank->vci_sock);
        rank->vci_sock = -1;

        return;
    }

    void* rank_ptr = mmap(NULL, PIM_RANK_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);

    if (rank_ptr == MAP_FAILED) {
        error_setg(errp, "cannot mmap %s: %s", dax_path, strerror(errno));
        return;
    }

    Error* err = NULL;
    memory_region_init_ram_ptr(&rank->rank, OBJECT(dev), TYPE_PIM_RANK, PIM_RANK_SIZE, rank_ptr);

    if (err) {
        close(fd);

        *errp = err;
        return;
    }

    // Adding regions as 0x20000 Byte chunks does not work, because qemu limits the region
    // count to the page size. One rank has more chunks than 4096.

    memory_region_init_alias(&rank->below_ci_alias, OBJECT(dev), TYPE_PIM_RANK, &rank->rank, 0, 0x20000);
    memory_region_init_alias(&rank->above_ci_alias, OBJECT(dev), TYPE_PIM_RANK, &rank->rank, 0x40000, PIM_RANK_SIZE - 0x40000);

    memory_region_add_subregion(&rank->virt_rank, 0, &rank->below_ci_alias);
    memory_region_add_subregion(&rank->virt_rank, 0x40000, &rank->above_ci_alias);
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

    memset(pim->ranks, 0, sizeof(pim->ranks));
    memory_region_init(&pim->root, obj, "pim-root-region", pim_get_size());

    // TODO: Error handling
    uint64_t active = discover_active_ranks();
    assert(active != UINT64_MAX);

    for (int i = 0; i < PIM_RANK_COUNT; ++i) {
        if (!(active & (1llu << i))) { continue; }

        PimRank* rank = (PimRank*) qdev_new(TYPE_PIM_RANK);
        rank->rank_nr = i;

        qdev_realize(DEVICE(rank), NULL, NULL);
        memory_region_add_subregion(&pim->root, PIM_RANK_SIZE * PIM_RANK_STRIDE * i, &rank->virt_rank);

        pim->ranks[i] = rank;
    }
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
    return PIM_REGION_SIZE;
}
