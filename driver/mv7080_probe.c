// SPDX-License-Identifier: GPL-2.0
//
// 2026 turtle2a <354865938+turtle2a@users.noreply.github.com>
/*
 * mv7080_probe - Stage 1 probe driver for a Marvell CN913x-class
 * PCIe endpoint NPU (PCI vendor:device 11ab:7080, VF 11ab:7081).
 *
 * Stage 1 scope only:
 *   - bind to the PF, map BAR0/BAR2/BAR4 read-only (no device writes)
 *   - locate and read the facility map published by the endpoint in BAR2
 *   - log the facility table to the kernel log for verification
 *
 * No ring setup, no doorbells, no netdev. Later stages build on this.
 */

#define MV7080_BUILD "2026-12-01-b41"

#include <linux/module.h>
#include <linux/pci.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/io-64-nonatomic-lo-hi.h>
#include <linux/workqueue.h>
#include <linux/dma-mapping.h>
#include <linux/printk.h>
#include <linux/netdevice.h>
#include <linux/etherdevice.h>
#include <linux/ethtool.h>
#include <linux/debugfs.h>
#include <linux/seq_file.h>
#include <linux/bitops.h>
#include <linux/hex.h>
#include <linux/if_ether.h>
#include <linux/if_vlan.h>
#include <linux/ip.h>
#include <linux/ipv6.h>
#include <linux/jiffies.h>
#include <linux/mutex.h>
#include <linux/skbuff.h>
#include <linux/spinlock.h>
#include <linux/sysfs.h>
#include <linux/device.h>
#include <linux/interrupt.h>
#include <linux/kobject.h>
#include <linux/kthread.h>
#include <linux/moduleparam.h>
#include <linux/msi.h>
#include <linux/of.h>
#include <linux/of_device.h>
#include <linux/of_irq.h>
#include <linux/pci_regs.h>
#include <linux/phy.h>
#include <linux/platform_device.h>
#include <linux/rtnetlink.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/version.h>
#include <linux/bitfield.h>
#include <linux/circ_buf.h>
#include <linux/clk.h>
#include <linux/dmapool.h>
#include <linux/errno.h>
#include <linux/jhash.h>
#include <linux/tcp.h>
#include <net/netfilter/nf_conntrack.h>
#include <linux/firmware.h>
#include <linux/fs.h>
#include <linux/if_bridge.h>
#include <linux/if_macvlan.h>
#include <linux/inetdevice.h>
#include <linux/iopoll.h>
#include <linux/irq.h>
#include <linux/kernel.h>
#include <linux/list.h>
#include <linux/miscdevice.h>
#include <linux/netdev_features.h>
#include <linux/notifier.h>
#include <linux/of_net.h>
#include <linux/phylink.h>
#include <linux/rhashtable.h>
#include <linux/sizes.h>
#include <linux/string.h>
#include <linux/timer.h>
#include <linux/types.h>

#define MV7080_VENDOR_ID	0x11ab
#define MV7080_DEVICE_ID	0x7080
#define MV7080_VF_DEVICE_ID	0x7081

/* BAR roles: 0 = giu/nwa/mvmgmt windows, 2 = ctrl + facility map, 4 = debug window */
#define MV7080_BAR_MMIO		0
#define MV7080_BAR_CTRL		2
#define MV7080_BAR_DBG		4

/* SR-IOV: the PF reports Initial/Total VFs = 8 (lspci capture); the live
 * limit is still read from the capability in mv7080_sriov_configure().
 */
#define MV7080_SRIOV_TOTAL_VFS	8

/* Armada hardware map. BAR0 = giu 16K then nwa 64K; BAR2 = ctrl 4K, mvmgmt 4K,
 * rpc 1M, barmap 4K (placed at the end of the 16M reserved window). */
#define MV7080_BARMAP_VERSION		0x00000005U	/* NPU_BARMAP_VERSION 0.5 */
#define MV7080_BARMAP_COOKIE		0xd0fac10dU	/* NPU_BARMAP_COOKIE */
#define MV7080_BARMAP_GIU_OFFSET	0x0000U
#define MV7080_BARMAP_GIU_SIZE		0x4000U
#define MV7080_BARMAP_MSIX_TBL_OFFSET	0x1000U		/* inside the giu window */
#define MV7080_BARMAP_NWA_OFFSET	0x4000U
#define MV7080_BARMAP_NWA_SIZE		0x10000U
#define MV7080_BARMAP_BAR0_TOTAL	0x14000U
#define MV7080_BARMAP_CTRL_OFFSET	0x0000U
#define MV7080_BARMAP_CTRL_SIZE		0x1000U
#define MV7080_BARMAP_MVMGMT_OFFSET	0x1000U
#define MV7080_BARMAP_MVMGMT_SIZE	0x1000U
#define MV7080_BARMAP_RPC_OFFSET	0x2000U
#define MV7080_BARMAP_RPC_SIZE		0x100000U
#define MV7080_BARMAP_BARMAP_SIZE	0x1000U
#define MV7080_BARMAP_BOOTCMD_SIZE	0x1000U

/* Facility types and per-facility doorbell vectors (facility_conf.h) */
#define MV7080_FACILITY_CONTROL		0
#define MV7080_FACILITY_MGMT_NETDEV	1
#define MV7080_FACILITY_NW_AGENT	2
#define MV7080_FACILITY_RPC		3
#define MV7080_FACILITY_GIU		4
#define MV7080_FACILITY_GIU_IRQ_CNT	4	/* t2h doorbells = rx queue vectors */
#define MV7080_FACILITY_RPC_IRQ_CNT	1
#define MV7080_FACILITY_MAX_DBELLS	32
#define MV7080_FACILITY_NAME_LEN	20
#define MV7080_DQ_TXQ_COUNT	1U	/* tx queues the host sends on; nq are registered */

/* rx/tx descriptor field offsets */
#define MV7080_DESC_PKT_OFFSET	0x04U	/* u8: data offset past the 64 B pad */
#define MV7080_DESC_BYTE_CNT	0x06U	/* le16 frame length */
#define MV7080_DESC_HASHKEY	0x0cU	/* le32 timestamp_hashkey -> skb->hash */
#define MV7080_DESC_BUFFER_ADDR	0x10U	/* le64 buffer dma address (tx) */
#define MV7080_DESC_COOKIE	0x18U	/* le64 bpool cookie */

/* Facility-map handshake window sits at the end of BAR2. */
#define MV7080_CTRL_WIN_SIZE	0x104000U	/* ctrl + facility-map window */
#define MV7080_FMAP_WIN_SIZE	0x2000U		/* facility-map sub-window */
#define MV7080_CTRL_COOKIE	0xafacafacU
#define MV7080_FMAP_MAGIC	0xd0fac10dU
#define MV7080_FMAP_VERSION	5U
#define MV7080_FMAP_ENTRIES	5U

#define MV7080_POLL_DELAY_US	1000
#define MV7080_POLL_RETRIES	1000	/* ~1s total */

/* Optional ring-index debug log, off by default; load with dbg_ring_log=1.
 * Throttled in the poll worker to roughly once a second. */
static bool dbg_ring_log;
module_param(dbg_ring_log, bool, 0444);
MODULE_PARM_DESC(dbg_ring_log, "Log mvmgmt tx/rx ring prod/cons indices (~1/s) when enabled (insmod-time only)");

/* Module parameters; names and descriptions follow giu_nic.c of the published GPL
 * source (pcie_ep_armada). Only feature_enable (bit0 = keep-alive watchdog) has behavior. */
#define AGNIC_FEATURES_KEEP_ALIVE_EN	BIT(0)

static int debug = -1;		/* >=16 also enables the ring index log */
module_param(debug, int, 0);
MODULE_PARM_DESC(debug, "Debug message level (0=Off, 1=probe, 16=All))");

static int num_tcs = 1;		/* no behavior yet */
module_param(num_tcs, int, 0444);
MODULE_PARM_DESC(num_tcs, "Number of TCs for both ingress and egress");

/* 0 = unset: rx_queues (default 4, as the live appliance) is used */
static int num_qs_per_tc;
module_param(num_qs_per_tc, int, 0444);
MODULE_PARM_DESC(num_qs_per_tc, "Number of queues per TC. 2 and above means RSS is enable");

static long cpu_mask;		/* no behavior yet; 0 = online cpus mask */
module_param(cpu_mask, long, 0444);
MODULE_PARM_DESC(cpu_mask, "CPU Mask (when set to 0 then online cpus mask will be used");

/* agnic maps this to the hash type as rss_mode + ING_HASH_TYPE_2_TUPLE when
 * more than one queue is used (giu_nic.c agnic_config_hw_queues)
 */
static int rss_mode;
module_param(rss_mode, int, 0444);
MODULE_PARM_DESC(rss_mode, "Set rss_mode (2TUPLE=0, 5TUPLE=1)");

static int default_queue;	/* no behavior yet */
module_param(default_queue, int, 0444);
MODULE_PARM_DESC(default_queue, "Set default queue for non IP frames");

static int msix_mode = 1;	/* bit0 = Rx vectors; Tx MSI-X not implemented */
module_param(msix_mode, int, 0444);
MODULE_PARM_DESC(msix_mode, "MSI-X Mode (Disabled=0, Rx=1, Tx=2, Rx & Tx=3");

static int feature_enable = AGNIC_FEATURES_KEEP_ALIVE_EN;
module_param(feature_enable, int, 0444);
MODULE_PARM_DESC(feature_enable, "Feature Enable Mask (Bit0=Keep-alive)");

/* Handshake word bits (ctrl window + 0x4). Target owns bits 0/2, host owns
 * bits 1/3. Bit 3 is a heartbeat the target clears, so the host must keep
 * re-setting it for as long as the device is to be considered usable.
 */
#define MV7080_HS_TARGET_INIT_DONE	BIT(0)
#define MV7080_HS_HOST_CONF_DONE	BIT(1)
#define MV7080_HS_TARGET_H2T_READY	BIT(2)
#define MV7080_HS_HOST_ALIVE		BIT(3)
#define MV7080_HS_WAIT_RETRIES		1000	/* ~1s at 1ms each */
#define MV7080_HEARTBEAT_JIFFIES	250	/* matches the target's expectation */

/* nwa (network ports) facility window in BAR0: offset 0x4000, size 0x10000. */
#define MV7080_NWA_WIN_OFFSET		0x4000U
#define MV7080_NWA_WIN_SIZE		0x10000U
#define MV7080_NWA_READY_MAGIC		0xcafebabeU	/* facility + 0x00, reads 0xcafebabe when ready */
#define MV7080_NWA_READY_LEN		0x34U		/* facility + 0x04, reads 0x34 when ready */

/* giu facility window: BAR0 offset 0, size 0x4000; giu must be up before nwa is used.
 * Offsets follow struct agnic_config_mem of the published GPL source (pcie_ep_armada). */
#define MV7080_GIU_WIN_OFFSET		0x0U
#define MV7080_GIU_WIN_SIZE		0x4000U
#define MV7080_GIU_STATUS_OFFSET	0x00U	/* struct agnic_config_mem.status */
#define MV7080_GIU_STATUS_DEV_READY		BIT(0)	/* AGNIC_CFG_STATUS_DEV_READY */
#define MV7080_GIU_STATUS_HOST_MGMT_READY	BIT(1)	/* AGNIC_CFG_STATUS_HOST_MGMT_READY */
#define MV7080_GIU_STATUS_DEV_MGMT_READY	BIT(2)	/* AGNIC_CFG_STATUS_DEV_MGMT_READY */
#define MV7080_GIU_CMD_Q_ADDR_OFFSET	0x10U	/* cmd_q.q_addr, u64 */
#define MV7080_GIU_CMD_Q_PROD_OFFSET	0x18U	/* cmd_q.q_prod_offs, u32 */
#define MV7080_GIU_CMD_Q_CONS_OFFSET	0x1cU	/* cmd_q.q_cons_offs, u32 */
#define MV7080_GIU_CMD_Q_LEN_OFFSET	0x20U	/* cmd_q.len, u32 */
#define MV7080_GIU_NOTIF_Q_ADDR_OFFSET	0x28U	/* notif_q.q_addr, u64 */
#define MV7080_GIU_NOTIF_Q_PROD_OFFSET	0x30U	/* notif_q.q_prod_offs, u32 */
#define MV7080_GIU_NOTIF_Q_CONS_OFFSET	0x34U	/* notif_q.q_cons_offs, u32 */
#define MV7080_GIU_NOTIF_Q_LEN_OFFSET	0x38U	/* notif_q.len, u32 */
#define MV7080_GIU_DEV_USE_SIZE_OFFSET	0x58U	/* dev_use_size, u32 -- BAR
						 * offset (past this struct)
						 * where the target wants the
						 * host to place producer/
						 * consumer index words; see
						 * agnic_init_q_indices() */
/* Ring geometry: 256 entries per ring, 64 B per descriptor (8 B header + 56 B data),
 * as in the published GPL source (pcie_ep_armada). */
#define MV7080_GIU_RING_LEN		256U
#define MV7080_GIU_DESC_SIZE		64U
#define MV7080_GIU_RING_BYTES		(MV7080_GIU_RING_LEN * MV7080_GIU_DESC_SIZE)
/* Bounded dev-ready wait mirrors agnic_netdev_init()'s own
 * timeout=1000 @ usleep_range(10000,20000) (~10-20s total).
 */
#define MV7080_GIU_DEV_READY_RETRIES	1000U
#define MV7080_GIU_DEV_READY_DELAY_US_MIN	10000U
#define MV7080_GIU_DEV_READY_DELAY_US_MAX	20000U
/* Bounded mgmt-ready wait mirrors agnic_mgmt_set_mgmt_queues()'s own
 * timeout=1000 @ usleep_range(1000,2000) (~1-2s total).
 */
#define MV7080_GIU_MGMT_READY_RETRIES	1000U

/* mvmgmt facility window: offset is relative to the ctrl window base per the
 * facility map (confirmed live, section 6e/6f of the interface notes).
 */
#define MV7080_MVMGMT_WIN_OFFSET	0x1000U
#define MV7080_MVMGMT_WIN_SIZE		0x1000U
#define MV7080_MVMGMT_PATTERN_WAIT	0xAA55AA55U
#define MV7080_MVMGMT_PATTERN_ACK	0xBB66BB66U
#define MV7080_MVMGMT_PATTERN_OFFSET	0x18U	/* facility-virt + 0x18 */
#define MV7080_MVMGMT_PATTERN_WARN_MS	5000	/* warn every 5 s and keep waiting: the NPU can take longer than any fixed timeout */

#define MV7080_MVMGMT_RING_CNT		1024U	/* 0x400 descriptors/ring */
#define MV7080_MVMGMT_DESC_SIZE		32U	/* bytes/descriptor */
#define MV7080_MVMGMT_MTU		9600U	/* MTU of the control link */
#define MV7080_MVMGMT_BUF_SIZE		0x2800U	/* bytes/buffer (10 KiB,
						 * covers MTU 9600 + eth hdr)
						 */
#define MV7080_MVMGMT_READY_MAGIC	0x1234567U

/* mvmgmt window: the host publishes the Rx/Tx control-struct bus addresses here, then clears the pattern word to 0. */
#define MV7080_MVMGMT_RX_CTRL_OFFSET	0x00U	/* facility-virt + 0x00, 8B */
#define MV7080_MVMGMT_TX_CTRL_OFFSET	0x08U	/* facility-virt + 0x08, 8B */

/* Queue arming: the host writes 0x80, then 0x82 once its rings are ready, and raises the link only after the NPU answers 0x83. */
#define MV7080_MVMGMT_ARM_OFFSET	0x10U	/* facility-virt + 0x10, 4B */
#define MV7080_MVMGMT_ARM_VALUE		0x80U
#define MV7080_MVMGMT_LINK_RINGS_READY	0x82U	/* host writes: rings ready */
#define MV7080_MVMGMT_LINK_UP		0x83U	/* target writes: link up ack */
#define MV7080_MVMGMT_ACTIVE_OFFSET	0x14U	/* facility-virt + 0x14, 1B */
#define MV7080_MVMGMT_ACTIVE_VALUE	0x01U

/* One ring descriptor, 0x20 bytes: flags (bit 31 OWN, bit 24 DONE), len, buffer bus address; the rest is host bookkeeping. */
#define MV7080_MVMGMT_DESC_OWN	BIT(31)
#define MV7080_MVMGMT_DESC_DONE	BIT(24)

struct mv7080_mvmgmt_desc {
	u32 flags;
	u32 len;
	dma_addr_t phys;
	void *virt;
	u64 rsvd18;
};

/* Per-ring control struct, 0x30 bytes, DMA-coherent; its bus address is published to the NPU and "ready" holds the 0x1234567 magic. */
struct mv7080_mvmgmt_ctrl {
	void *desc_virt;	/* +0x00: descriptor array CPU pointer */
	u64 rsvd08;		/* +0x08: unused in this facility version */
	u32 count;		/* +0x10 */
	u32 mask;		/* +0x14: count - 1 */
	u32 prod_idx;		/* +0x18 */
	u32 cons_idx;		/* +0x1c */
	u32 ready;		/* +0x20: target polls for MV7080_MVMGMT_READY_MAGIC */
	u32 rsvd24;		/* +0x24 */
	dma_addr_t desc_dma;	/* +0x28: descriptor array bus address */
};

struct mv7080_mvmgmt_ring {
	struct mv7080_mvmgmt_ctrl *ctrl;	/* CPU view of the 0x30B control struct */
	dma_addr_t ctrl_dma;
	struct mv7080_mvmgmt_desc *desc;	/* CPU view of the descriptor array */
	dma_addr_t desc_dma;
	unsigned int count;
	/* Tx only: host-private free-slot index; the NPU never writes tx.cons_idx back, so slots are reclaimed on a timer. */
	u32 local_cons;
};

struct mv7080_fmap_entry {
	u32 bar;	/* 0 = BAR0, 1 = BAR2 */
	u32 type;	/* facility id */
	u32 offset;	/* offset within the named BAR */
	u32 size;
};

#define MV7080_DQ_MAXRXQ	4U

/* One ingress queue: rx ring + its own buffer-pool ring and buffers */
struct mv7080_rxq {
	void *rx_virt, *bp_virt;
	dma_addr_t rx_dma, bp_dma;
	void **bp_buf;
	dma_addr_t *bp_dma_arr;
	u32 idx_rx, idx_bp;	/* ring index words: rx prod/cons, bp prod/cons */
	u32 rx_cons, bp_prod, rx_pkts;
};

/* fastpath flow programming: the NPU names each microflow it learns in the rx
 * metadata; the host answers with the action for that id (usfp sp2fp_conn /
 * sp2fp_mflow). learn[] maps the on-wire tuple of a received frame to the id,
 * slot[] is the host copy of the connections handed to the NPU.
 */
#define MV7080_FP_SLOTS		16U
#define MV7080_FP_LEARN_SZ	1024U
struct mv7080_fp_learn {
	__be32 saddr, daddr;
	__be16 sport, dport;
	u8 proto;
	u32 ident;		/* raw usfp mflow ident: id, rev, valid */
};

struct mv7080_fp_dir {
	u32 want;		/* ident on the latest forwarded packet */
	u32 prog;		/* ident programmed in the NPU, 0 = none */
	unsigned long t_prog;
	bool pending;
	u8 lif;			/* egress next hop */
	u16 mtu;
	u8 dmac[ETH_ALEN], smac[ETH_ALEN];
};

struct mv7080_fp_slot {
	struct nf_conn *ct;	/* reference held while the slot is used */
	u16 rev;
	bool created, dead;
	struct mv7080_fp_dir d[2];
};

struct mv7080_dev {
	struct pci_dev *pdev;
	void __iomem *bar0;
	void __iomem *bar2;
	void __iomem *bar4;
	void __iomem *ctrl_win;	/* handshake word lives at ctrl_win + 4 */
	void __iomem *mvmgmt_win;	/* mvmgmt facility window */
	struct delayed_work heartbeat_work;
	bool heartbeat_active;

	struct mv7080_mvmgmt_ring mvmgmt_rx;
	struct mv7080_mvmgmt_ring mvmgmt_tx;
	struct net_device *mvmgmt_ndev;
	struct delayed_work mvmgmt_rx_poll;
	bool mvmgmt_rx_poll_active;
	spinlock_t mvmgmt_tx_lock;
	int mvmgmt_irq;	/* mvmgmt's t2h dbell MSI-X vector, or -1 if unavailable */
	int rxq_irq[MV7080_DQ_MAXRXQ];	/* giu t2h dbell vectors 1..N, 0 = none */
	atomic_t rxq_irqs;
	bool mvmgmt_link_up;	/* true once target has written back LINK_UP (0x83) */

	struct net_device *port_ndev[16];	/* per-port adapters (nwa_netdev) */
	unsigned int nports;
	struct mutex pf_rx_lock;	/* serialises mv7080_pf_set_rx_mode() */
	struct work_struct pf_rx_work;	/* ndo_set_rx_mode is atomic: defer the mgmt cmds */
	bool pf_rx_ready;		/* PF queues up; rx mode may be sent */
	u32 pf_rx_flags;		/* MV7080_PF_UC_PROMISC / MV7080_PF_MC_PROMISC */
	u8 pf_mc[10][ETH_ALEN];		/* shadow of mc addrs held in hw */
	unsigned int pf_mc_cnt;
	struct mutex nwa_lock;		/* serialises the nwa mailbox */
	struct delayed_work link_work;	/* mvpN carrier from port STATE */
	bool link_work_active;
	struct delayed_work nwa_probe_work;	/* periodic nwa ready-check */
	bool nwa_probe_active;
	bool nwa_ready;		/* true once nwa's ready signature was seen */
	unsigned int giu_poll_count;	/* DEV_READY polls, per probe */
	unsigned int nwa_gate_count;	/* polls spent waiting on giu_ready */
	bool giu_link_up;		/* NC_PF_LINK_CHANGE link_status from the NPU */
	unsigned long giu_link_up_at;	/* jiffies of the last link-up notif */
	unsigned int nwa_link_wait;	/* nwa probe polls spent waiting on link-up */
	bool giu_link_nudge;		/* link-up seen: re-publish bpool producer indices */
	unsigned long rxdiag_next;	/* jiffies of next periodic rx diag line */
	unsigned int rxdiag_cnt;
	u16 mgmt_cmd_idx;		/* last giu mgmt cmd cookie */
	/* rpc facility: [0] low prio ring, [1] high prio ring 0 */
	struct mutex rpc_lock;
	void *rpc_buf[2];
	dma_addr_t rpc_buf_dma[2];
	u64 rpc_posted;
	bool rpc_ready;
	bool rpc_failed;
	/* fastpath (usfp_firewall) start-up state */
#define MV7080_FP_PI_MAX	512U	/* response buffer for struct platform_info (232 B in the GPL source) */
	bool fp_started;
	bool fp_active;
	u8 fp_pi[MV7080_FP_PI_MAX];
	u32 fp_pi_len;
	int fp_pi_ret;
	u32 fp_cfg_sent;
	int fp_ret[3];
	u64 fp_rx_meta;		/* rx frames carrying the fp2sp metadata magic */
	u64 fp_rx_flow;		/* ... of which the NPU supplied a microflow id */
	u32 fp_rx_last_flow;
	struct notifier_block fp_nb;
	spinlock_t fp_lock;	/* fp_learn, fp_slot */
	struct delayed_work fp_work;
	struct mv7080_fp_learn fp_learn[MV7080_FP_LEARN_SZ];
	struct mv7080_fp_slot fp_slot[MV7080_FP_SLOTS];
	u32 fp_n_nhop, fp_n_create, fp_n_mflow, fp_n_reclaim, fp_n_err;
	int fp_rc_nhop, fp_rc_create, fp_rc_mflow, fp_rc_reclaim, fp_rc_luid;
	u64 fp_tx_echo_pkts;
	void *dq_tx_virt;
	dma_addr_t dq_tx_dma;
	/* egress queues 1..nq-1 are registered (num_qs_per_tc), host sends on queue 0 */
	void *dq_txx_virt[MV7080_DQ_MAXRXQ];
	dma_addr_t dq_txx_dma[MV7080_DQ_MAXRXQ];
	struct mv7080_rxq dq_q[MV7080_DQ_MAXRXQ];
	u32 dq_nq;
	u32 dq_buf_sz;
	u8 dq_dma_engines;	/* CC_GET_CAPABILITIES egress_dma_engines */
	bool dq_enabled;
	struct delayed_work dq_poll_work;
	bool dq_poll_active;
	u32 dq_last_sig;
	unsigned long pf_stats_next;
	void *dq_tx_buf;		/* single test frame, reused */
	void *dq_txs_virt;		/* per-port tx slots: [tag][meta][frame] */
	dma_addr_t dq_txs_dma;
	spinlock_t dq_tx_lock;
	struct timer_list ka_wd;	/* keep-alive watchdog: no NC_PF_KEEP_ALIVE -> ports down */
	struct work_struct ka_wd_work;
	bool ka_wd_init;
	dma_addr_t dq_tx_buf_dma;
	u32 dq_tx_prod;		/* host-side shadow */
	u32 dq_tx_pkts;
	unsigned int nwa_poll_count;	/* polls of the nwa ready signature */

	struct dentry *debugfs_dir;	/* /sys/kernel/debug/mv7080/<pci-name> */
	struct delayed_work giu_probe_work;	/* giu facility bring-up */
	bool giu_probe_active;
	bool giu_ready;		/* true once HOST_MGMT_READY handshake done */
	void *giu_cmd_ring_virt;
	dma_addr_t giu_cmd_ring_dma;
	void *giu_notif_ring_virt;
	dma_addr_t giu_notif_ring_dma;
};

static int mv7080_wait_u32(void __iomem *addr, u32 want, const char *what)
{
	int i;

	for (i = 0; i < MV7080_POLL_RETRIES; i++) {
		if (ioread32(addr) == want)
			return 0;
		udelay(MV7080_POLL_DELAY_US);
	}
	pr_debug("mv7080: timed out waiting for %s (0x%08x)\n", what, want);
	return -ETIMEDOUT;
}

static int mv7080_read_fmap(struct mv7080_dev *mv)
{
	void __iomem *fmap_win;
	resource_size_t bar2_len;
	u32 cookie, version, magic;
	int i, ret;

	bar2_len = pci_resource_len(mv->pdev, 2);
	if (bar2_len < MV7080_CTRL_WIN_SIZE)
		return -EINVAL;

	mv->ctrl_win = mv->bar2 + (bar2_len - MV7080_CTRL_WIN_SIZE);
	fmap_win = mv->bar2 + (bar2_len - MV7080_FMAP_WIN_SIZE);

	ret = mv7080_wait_u32(mv->ctrl_win, MV7080_CTRL_COOKIE, "ctrl cookie");
	if (ret)
		return ret;
	cookie = ioread32(mv->ctrl_win);
	dev_info(&mv->pdev->dev, "ctrl cookie 0x%08x, handshake 0x%08x\n",
		 cookie, ioread32(mv->ctrl_win + 4));

	version = ioread32(fmap_win);
	magic = ioread32(fmap_win + 4);
	if (magic != MV7080_FMAP_MAGIC || version != MV7080_FMAP_VERSION) {
		dev_err(&mv->pdev->dev,
			"facility-map mismatch: version=%u magic=0x%08x\n",
			version, magic);
		return -EINVAL;
	}

	dev_info(&mv->pdev->dev, "facility map version %u, %u entries\n",
		 version, MV7080_FMAP_ENTRIES);

	for (i = 0; i < MV7080_FMAP_ENTRIES; i++) {
		void __iomem *e = fmap_win + 8 + i * sizeof(struct mv7080_fmap_entry);
		u32 bar = ioread32(e);
		u32 type = ioread32(e + 4);
		u32 off = ioread32(e + 8);
		u32 size = ioread32(e + 12);

		dev_info(&mv->pdev->dev,
			 "  %d) BAR%d type=%u offset=0x%06x size=0x%06x\n",
			 i, bar ? 2 : 0, type, off, size);
	}

	return 0;
}

/* Wait for the target-owned handshake bits, then raise the host's own bits
 * (host conf done + host alive). All other bits are left as found: we must
 * not clobber the target's bits with a stale read-modify-write.
 */
static int mv7080_handshake(struct mv7080_dev *mv)
{
	u32 hs;
	int i;

	for (i = 0; i < MV7080_HS_WAIT_RETRIES; i++) {
		hs = ioread32(mv->ctrl_win + 4);
		if (hs & MV7080_HS_TARGET_INIT_DONE)
			break;
		usleep_range(500, 1000);
	}
	if (!(hs & MV7080_HS_TARGET_INIT_DONE)) {
		dev_err(&mv->pdev->dev, "target init not seen, handshake=0x%x\n", hs);
		return -ETIMEDOUT;
	}

	iowrite32(hs | MV7080_HS_HOST_CONF_DONE | MV7080_HS_HOST_ALIVE,
		  mv->ctrl_win + 4);
	dev_info(&mv->pdev->dev, "handshake: host conf done, handshake now 0x%x\n",
		 ioread32(mv->ctrl_win + 4));
	return 0;
}

/* The host-alive bit is a heartbeat the target clears; keep re-setting it
 * on the same cadence the target expects (section 3 of the interface notes).
 */
static void mv7080_heartbeat(struct work_struct *work)
{
	struct mv7080_dev *mv = container_of(to_delayed_work(work),
					      struct mv7080_dev, heartbeat_work);
	u32 hs = ioread32(mv->ctrl_win + 4);

	iowrite32(hs | MV7080_HS_HOST_ALIVE, mv->ctrl_win + 4);
	schedule_delayed_work(&mv->heartbeat_work, MV7080_HEARTBEAT_JIFFIES);
}

static void mv7080_mvmgmt_free_ring(struct device *dev,
				     struct mv7080_mvmgmt_ring *ring)
{
	unsigned int i;

	if (ring->desc) {
		for (i = 0; i < ring->count; i++) {
			if (ring->desc[i].virt)
				dma_free_coherent(dev, MV7080_MVMGMT_BUF_SIZE,
						   ring->desc[i].virt,
						   ring->desc[i].phys);
		}
		dma_free_coherent(dev, ring->count * sizeof(*ring->desc),
				   ring->desc, ring->desc_dma);
		ring->desc = NULL;
	}
	if (ring->ctrl) {
		dma_free_coherent(dev, sizeof(*ring->ctrl), ring->ctrl, ring->ctrl_dma);
		ring->ctrl = NULL;
	}
}

static int mv7080_mvmgmt_alloc_ring(struct device *dev,
				     struct mv7080_mvmgmt_ring *ring)
{
	unsigned int i;

	ring->count = MV7080_MVMGMT_RING_CNT;

	ring->ctrl = dma_alloc_coherent(dev, sizeof(*ring->ctrl),
					 &ring->ctrl_dma, GFP_KERNEL);
	if (!ring->ctrl)
		return -ENOMEM;

	ring->desc = dma_alloc_coherent(dev,
					 ring->count * sizeof(*ring->desc),
					 &ring->desc_dma, GFP_KERNEL);
	if (!ring->desc) {
		dma_free_coherent(dev, sizeof(*ring->ctrl), ring->ctrl, ring->ctrl_dma);
		ring->ctrl = NULL;
		return -ENOMEM;
	}

	for (i = 0; i < ring->count; i++) {
		void *buf = dma_alloc_coherent(dev, MV7080_MVMGMT_BUF_SIZE,
						&ring->desc[i].phys, GFP_KERNEL);
		if (!buf) {
			mv7080_mvmgmt_free_ring(dev, ring);
			return -ENOMEM;
		}
		ring->desc[i].virt = buf;
		ring->desc[i].len = 0;
		ring->desc[i].flags = 0;
	}

	/* Populate the control struct last, once the descriptor array and all
	 * its buffers are fully set up; this is what gets published to the
	 * target below.
	 */
	ring->ctrl->desc_virt = ring->desc;
	ring->ctrl->desc_dma = ring->desc_dma;
	ring->ctrl->count = ring->count;
	ring->ctrl->mask = ring->count - 1;
	ring->ctrl->prod_idx = 0;
	ring->ctrl->cons_idx = 0;
	ring->ctrl->ready = 0;

	return 0;
}

/* Publishes the Rx/Tx control-struct bus addresses into the mvmgmt facility
 * window, arms both rings' ready markers, then clears the pattern/ack word
 * (MV7080_MVMGMT_PATTERN_OFFSET) as the "rings are live" signal to the
 * target. Both addresses and both ready markers are written before the
 * trigger is cleared so the target never observes a half-published pair.
 */
static void mv7080_mvmgmt_publish_rings(struct mv7080_dev *mv)
{
	lo_hi_writeq(mv->mvmgmt_rx.ctrl_dma,
		     mv->mvmgmt_win + MV7080_MVMGMT_RX_CTRL_OFFSET);
	lo_hi_writeq(mv->mvmgmt_tx.ctrl_dma,
		     mv->mvmgmt_win + MV7080_MVMGMT_TX_CTRL_OFFSET);
	mv->mvmgmt_rx.ctrl->ready = MV7080_MVMGMT_READY_MAGIC;
	mv->mvmgmt_tx.ctrl->ready = MV7080_MVMGMT_READY_MAGIC;
	wmb();
	iowrite32(0, mv->mvmgmt_win + MV7080_MVMGMT_PATTERN_OFFSET);
}

/* Rx poll worker: drains the ring by index comparison (cons_idx != prod_idx)
 * regardless of whether an IRQ fires; the per-descriptor OWN/DONE flags are
 * set purely for protocol fidelity with the target, not as the gating
 * condition. mv7080_mvmgmt_irq() below just asks this to run immediately
 * instead of waiting out its timer, it does no ring work itself.
 */
#define MV7080_MVMGMT_POLL_JIFFIES	2	/* ~8ms at HZ=250 */

/* Optional debug log of ring prod/cons indices, gated by dbg_ring_log
 * (off by default). Throttled to roughly once a second (POLL_JIFFIES * 125
 * at HZ=250) regardless of how often the poll worker runs.
 */
static void mv7080_mvmgmt_dbg_log_idx(struct mv7080_dev *mv)
{
	static unsigned int count;

	if (!dbg_ring_log && debug < 16)
		return;
	if (++count % 125)
		return;
	dev_info(&mv->pdev->dev,
		 "mvmgmt dbg: tx prod=%u cons=%u local_cons=%u | rx prod=%u cons=%u\n",
		 mv->mvmgmt_tx.ctrl->prod_idx, mv->mvmgmt_tx.ctrl->cons_idx,
		 mv->mvmgmt_tx.local_cons,
		 mv->mvmgmt_rx.ctrl->prod_idx, mv->mvmgmt_rx.ctrl->cons_idx);
}

/* Tx reclaim: the NPU never writes tx.cons_idx back, so posted slots are released here on each tick. */
static void mv7080_mvmgmt_tx_reclaim(struct mv7080_dev *mv)
{
	struct mv7080_mvmgmt_ring *ring = &mv->mvmgmt_tx;
	unsigned long irqflags;

	spin_lock_irqsave(&mv->mvmgmt_tx_lock, irqflags);
	ring->local_cons = ring->ctrl->prod_idx;
	spin_unlock_irqrestore(&mv->mvmgmt_tx_lock, irqflags);
}

/* Drives the pcinet_link_worker state machine on MV7080_MVMGMT_ARM_OFFSET.
 * pcinet_open() only ever writes the initial ARM_VALUE (0x80); it is this
 * periodic worker, on the target's own driver, that advances 0x80 -> 0x82
 * (once rings/ready-magic are in place) and then waits for the word to come
 * back as 0x83 -- written by the target, not the host -- before arming the
 * dbell IRQ and raising carrier. We already did the ring-alloc/ready-magic
 * equivalent of pcinet_init_port_isra_0() back in probe(), so there is
 * nothing left to do for the 0x80->0x82 step but the write itself.
 * Returns true once the link is confirmed up (so the caller can skip the
 * ring-drain below until there is actually something to drain).
 */
static bool mv7080_mvmgmt_link_poll(struct mv7080_dev *mv)
{
	u32 state;

	if (mv->mvmgmt_link_up)
		return true;

	state = ioread32(mv->mvmgmt_win + MV7080_MVMGMT_ARM_OFFSET);
	if (state == MV7080_MVMGMT_ARM_VALUE) {
		iowrite32(MV7080_MVMGMT_LINK_RINGS_READY,
			  mv->mvmgmt_win + MV7080_MVMGMT_ARM_OFFSET);
		return false;
	}
	if (state != MV7080_MVMGMT_LINK_UP)
		return false;

	if (mv->mvmgmt_irq >= 0)
		enable_irq(mv->mvmgmt_irq);
	netif_carrier_on(mv->mvmgmt_ndev);
	mv->mvmgmt_link_up = true;
	dev_info(&mv->pdev->dev,
		 "mvmgmt: link up (target ack 0x%x on arm word)\n", state);
	return true;
}

static void mv7080_mvmgmt_rx_poll(struct work_struct *work)
{
	struct mv7080_dev *mv = container_of(to_delayed_work(work),
					      struct mv7080_dev, mvmgmt_rx_poll);
	struct mv7080_mvmgmt_ring *ring = &mv->mvmgmt_rx;
	struct mv7080_mvmgmt_ctrl *ctrl = ring->ctrl;
	struct net_device *ndev = mv->mvmgmt_ndev;
	u32 cons = ctrl->cons_idx;

	mv7080_mvmgmt_tx_reclaim(mv);
	mv7080_mvmgmt_dbg_log_idx(mv);

	if (!mv7080_mvmgmt_link_poll(mv))
		goto reschedule;

	while (cons != ctrl->prod_idx) {
		struct mv7080_mvmgmt_desc *desc = &ring->desc[cons];
		u32 len = desc->len;

		if (len > 0 && len <= MV7080_MVMGMT_BUF_SIZE) {
			struct sk_buff *skb = netdev_alloc_skb(ndev, len);

			if (skb) {
				skb_put_data(skb, desc->virt, len);
				skb->protocol = eth_type_trans(skb, ndev);
				netif_rx(skb);
				ndev->stats.rx_packets++;
				ndev->stats.rx_bytes += len;
			} else {
				ndev->stats.rx_dropped++;
			}
		} else if (len != 0) {
			ndev->stats.rx_errors++;
		}

		desc->flags = (desc->flags & ~MV7080_MVMGMT_DESC_OWN) |
			      MV7080_MVMGMT_DESC_DONE;
		desc->len = 0;
		cons = (cons + 1) & ctrl->mask;
		ctrl->cons_idx = cons;
	}

reschedule:
	if (mv->mvmgmt_rx_poll_active)
		schedule_delayed_work(&mv->mvmgmt_rx_poll, MV7080_MVMGMT_POLL_JIFFIES);
}

/* NPU-to-host MSI-X doorbell for mvmgmt (Rx notification only): the handler just runs the poll worker at once. */
static irqreturn_t mv7080_mvmgmt_irq(int irq, void *data)
{
	struct mv7080_dev *mv = data;

	mod_delayed_work(system_wq, &mv->mvmgmt_rx_poll, 0);
	return IRQ_HANDLED;
}

/* Optional extra start delays for experiments. Default 0: the NPU's own
 * dev-ready already gives the needed gap. */
static unsigned int giu_start_ms;
module_param(giu_start_ms, uint, 0444);
MODULE_PARM_DESC(giu_start_ms, "extra delay after PCI probe before giu bring-up (default 0)");
static unsigned int nwa_after_giu_ms;
module_param(nwa_after_giu_ms, uint, 0444);
MODULE_PARM_DESC(nwa_after_giu_ms, "extra delay after giu start before NWA probe (default 0)");

static bool rx_msix = true;
module_param(rx_msix, bool, 0444);
MODULE_PARM_DESC(rx_msix, "mgmt_init_test>=1: also arm giu t2h MSI-X vectors 1..4 and give each rx queue msix_id=q+1 (giu-db0..3 = MSI-X 1..4); 0 = msix_id 0 (b7/b8)");

/* agnic cpu_mask: 0 = all online cpus; any other value must be a subset of
 * the online cpus (giu_nic.c agnic_get_available_cpus)
 */
static int mv7080_avail_cpus(struct cpumask *avail)
{
	unsigned long m = cpu_mask;
	unsigned int c;

	cpumask_clear(avail);
	for_each_set_bit(c, &m, BITS_PER_LONG) {
		if (c >= nr_cpu_ids)
			return -EINVAL;
		cpumask_set_cpu(c, avail);
	}
	if (cpumask_empty(avail))
		cpumask_copy(avail, cpu_online_mask);
	return cpumask_subset(avail, cpu_online_mask) ? 0 : -EINVAL;
}

/* rx_msix, and agnic msix_mode bit0 (Rx) must both allow the Rx vectors */
#define MV7080_RX_MSIX()	(rx_msix && (msix_mode & 1))

/* giu rx doorbell: the queues are still drained by the poller, this only
 * counts so the vector can be seen firing in /proc/interrupts.
 */
static irqreturn_t mv7080_rxq_irq(int irq, void *data)
{
	struct mv7080_dev *mv = data;

	atomic_inc(&mv->rxq_irqs);
	/* agnic_rx_irq_handler() schedules napi; here the giu-db rx vector runs
	 * the ring poll at once instead of waiting for its timer
	 */
	if (READ_ONCE(mv->dq_poll_active))
		mod_delayed_work(system_wq, &mv->dq_poll_work, 0);
	return IRQ_HANDLED;
}

/* Best-effort: if no MSI-X vector can be had, mvmgmt_irq stays -1 and the
 * driver falls back to pure timer polling exactly as before.
 */
static void mv7080_mvmgmt_irq_init(struct mv7080_dev *mv)
{
	struct device *dev = &mv->pdev->dev;
	int irq, ret, q, nvec, want = MV7080_RX_MSIX() ? 1 + MV7080_DQ_MAXRXQ : 1;

	mv->mvmgmt_irq = -1;
	ret = pci_alloc_irq_vectors(mv->pdev, 1, want, PCI_IRQ_MSIX);
	if (ret < 0) {
		dev_info(dev, "mvmgmt: no MSI-X vector (%d), staying in pure-poll mode\n", ret);
		return;
	}
	nvec = ret;
	irq = pci_irq_vector(mv->pdev, 0);
	if (irq < 0) {
		dev_info(dev, "mvmgmt: pci_irq_vector failed (%d), staying in pure-poll mode\n", irq);
		pci_free_irq_vectors(mv->pdev);
		return;
	}
	ret = request_irq(irq, mv7080_mvmgmt_irq, 0, "mv7080-mvmgmt", mv);
	if (ret) {
		dev_info(dev, "mvmgmt: request_irq failed (%d), staying in pure-poll mode\n", ret);
		pci_free_irq_vectors(mv->pdev);
		return;
	}
	mv->mvmgmt_irq = irq;
	for (q = 0; q < MV7080_DQ_MAXRXQ && q + 1 < nvec; q++) {
		int v = pci_irq_vector(mv->pdev, q + 1);

		if (v >= 0 && !request_irq(v, mv7080_rxq_irq, 0, "mv7080-giu-db", mv))
			mv->rxq_irq[q] = v;
	}
	if (MV7080_RX_MSIX())
		dev_info(dev, "giu: %d MSI-X vector(s) allocated, rx doorbell irqs armed: %d %d %d %d\n",
			 nvec, mv->rxq_irq[0], mv->rxq_irq[1], mv->rxq_irq[2], mv->rxq_irq[3]);
	disable_irq(mv->mvmgmt_irq);	/* armed per-open, like mv_dbell_enable()/disable() */
	dev_info(dev, "mvmgmt: t2h dbell MSI-X vector armed (irq %d)\n", mv->mvmgmt_irq);
}

/* mvmgmt0's Tx/Rx data path is now wired to the real rings: Tx copies into
 * the next free descriptor and hands it to the target via the OWN bit plus
 * the shared prod_idx; Rx is drained by mv7080_mvmgmt_rx_poll() above.
 */
static int mv7080_mvmgmt_open(struct net_device *ndev)
{
	struct mv7080_dev *mv = dev_get_drvdata(ndev->dev.parent);

	if (!mv->mvmgmt_rx.ctrl || !mv->mvmgmt_tx.ctrl)
		return -ENODEV;

	mv->mvmgmt_rx_poll_active = true;
	mv->mvmgmt_link_up = false;
	/* Initial state write pcinet_open() does unconditionally before
	 * queuing its periodic link worker; carrier/IRQ are NOT raised here
	 * -- mv7080_mvmgmt_link_poll(), called from the Rx poll worker on
	 * each tick, drives 0x80 -> 0x82 -> (target's own) 0x83 and only
	 * then arms the dbell IRQ and carrier. See MV7080_MVMGMT_ARM_OFFSET.
	 */
	iowrite32(MV7080_MVMGMT_ARM_VALUE, mv->mvmgmt_win + MV7080_MVMGMT_ARM_OFFSET);
	iowrite8(MV7080_MVMGMT_ACTIVE_VALUE, mv->mvmgmt_win + MV7080_MVMGMT_ACTIVE_OFFSET);
	mv->mvmgmt_rx_poll_active = true;
	schedule_delayed_work(&mv->mvmgmt_rx_poll, MV7080_MVMGMT_POLL_JIFFIES);
	return 0;
}

static int mv7080_mvmgmt_stop(struct net_device *ndev)
{
	struct mv7080_dev *mv = dev_get_drvdata(ndev->dev.parent);

	netif_carrier_off(ndev);
	if (mv->mvmgmt_irq >= 0 && mv->mvmgmt_link_up)
		disable_irq(mv->mvmgmt_irq);
	mv->mvmgmt_link_up = false;
	mv->mvmgmt_rx_poll_active = false;
	cancel_delayed_work_sync(&mv->mvmgmt_rx_poll);
	return 0;
}

static netdev_tx_t mv7080_mvmgmt_xmit(struct sk_buff *skb, struct net_device *ndev)
{
	struct mv7080_dev *mv = dev_get_drvdata(ndev->dev.parent);
	struct mv7080_mvmgmt_ring *ring = &mv->mvmgmt_tx;
	struct mv7080_mvmgmt_ctrl *ctrl = ring->ctrl;
	struct mv7080_mvmgmt_desc *desc;
	unsigned long irqflags;
	u32 next;

	if (skb->len > MV7080_MVMGMT_BUF_SIZE) {
		dev_kfree_skb_any(skb);
		ndev->stats.tx_dropped++;
		return NETDEV_TX_OK;
	}

	spin_lock_irqsave(&mv->mvmgmt_tx_lock, irqflags);

	next = (ctrl->prod_idx + 1) & ctrl->mask;
	if (next == ring->local_cons) {
		spin_unlock_irqrestore(&mv->mvmgmt_tx_lock, irqflags);
		ndev->stats.tx_dropped++;
		dev_kfree_skb_any(skb);
		return NETDEV_TX_OK;
	}

	desc = &ring->desc[ctrl->prod_idx];
	skb_copy_bits(skb, 0, desc->virt, skb->len);
	desc->len = skb->len;
	desc->flags = (desc->flags & ~MV7080_MVMGMT_DESC_DONE) | MV7080_MVMGMT_DESC_OWN;
	wmb();
	ctrl->prod_idx = next;

	spin_unlock_irqrestore(&mv->mvmgmt_tx_lock, irqflags);

	ndev->stats.tx_packets++;
	ndev->stats.tx_bytes += skb->len;
	dev_kfree_skb_any(skb);
	return NETDEV_TX_OK;
}

static const struct net_device_ops mv7080_mvmgmt_netdev_ops = {
	.ndo_open       = mv7080_mvmgmt_open,
	.ndo_stop       = mv7080_mvmgmt_stop,
	.ndo_start_xmit = mv7080_mvmgmt_xmit,
};

/* Read-only check of the nwa facility: wait for its ready signature, retrying about once a second, and log the header words. */
#define MV7080_NWA_PROBE_JIFFIES	250	/* ~1s at HZ=250 */
#define MV7080_NWA_PROBE_WARN_EVERY	10	/* log a retry note every ~10s */
/* Bounded waits (previously unbounded, unlike giu's capped retries).
 * The gate cap exceeds giu's own worst case (~10-20s dev-ready + ~1-2s
 * mgmt-ready); the poll cap (~15 min) covers a slow post-power-cycle
 * target while still ending with a clear verdict in dmesg.
 */
#define MV7080_NWA_GATE_MAX_POLLS	60
/* the first NWA message follows giu link-up by about 6 s */
#define MV7080_NWA_AFTER_LINK_MS	6000
#define MV7080_NWA_LINK_WAIT_POLLS	90
#define MV7080_NWA_POLL_MAX		900

static unsigned int nwa_poll_max = MV7080_NWA_POLL_MAX;
module_param(nwa_poll_max, uint, 0644);
MODULE_PARM_DESC(nwa_poll_max, "Max nwa ready polls once giu is ready before giving up (default 900)");

static unsigned int nwa_poll_interval_ms = 1000;
module_param(nwa_poll_interval_ms, uint, 0644);
MODULE_PARM_DESC(nwa_poll_interval_ms, "Interval between nwa ready polls in ms (default 1000)");

/* rpc facility window: ctrl window + 0x2000, 1 MB (facility map entry 4,
 * BAR2 type 3). Read-only here; one h2t doorbell, no t2h.
 */
#define MV7080_RPC_WIN_OFFSET		0x2000U
#define MV7080_DIAG_EVERY_POLLS		60	/* ~1/min at the default interval */
#define MV7080_DIAG_NOTIF_MAX		4

/* Read-only snapshot of everything the host can see about the target:
 * ctrl/h2t-dbell table, rpc window head, giu config + ring indices + any
 * pending notif descriptors, and a full scan of the nwa window. Nothing
 * is written and no consumer index is advanced.
 */
static void mv7080_diag(struct mv7080_dev *mv)
{
	struct device *dev = &mv->pdev->dev;
	void __iomem *nwa_win = mv->bar0 + MV7080_NWA_WIN_OFFSET;
	void __iomem *giu_win = mv->bar0 + MV7080_GIU_WIN_OFFSET;
	void __iomem *rpc_win = mv->ctrl_win + MV7080_RPC_WIN_OFFSET;
	u32 off, v, nz = 0, first_off = 0, first_v = 0;
	u32 dus, cmd_p, cmd_c, notif_p, notif_c, n, i;
	u8 buf[0x20];

	for (i = 0; i < sizeof(buf); i += 4)
		*(u32 *)(buf + i) = ioread32(mv->ctrl_win + i);
	print_hex_dump(KERN_INFO, "mv7080 diag ctrl: ", DUMP_PREFIX_OFFSET,
		       16, 4, buf, sizeof(buf), false);

	for (i = 0; i < sizeof(buf); i += 4)
		*(u32 *)(buf + i) = ioread32(rpc_win + i);
	print_hex_dump(KERN_INFO, "mv7080 diag rpc: ", DUMP_PREFIX_OFFSET,
		       16, 4, buf, sizeof(buf), false);

	for (off = 0; off < MV7080_NWA_WIN_SIZE; off += 4) {
		v = ioread32(nwa_win + off);
		if (v && !nz++) {
			first_off = off;
			first_v = v;
		}
		if (v && nz <= 32)
			dev_info(dev, "diag nwa nz: +0x%05x = 0x%08x\n", off, v);
	}
	if (nz)
		dev_info(dev, "diag nwa window: %u non-zero words, first at +0x%x = 0x%08x\n",
			 nz, first_off, first_v);
	else
		dev_info(dev, "diag nwa window: all zero (0x%x bytes)\n",
			 MV7080_NWA_WIN_SIZE);

	dus = ioread32(giu_win + MV7080_GIU_DEV_USE_SIZE_OFFSET);
	for (i = 0; i < 6; i++)
		buf[i] = ioread8(giu_win + 4 + i);
	dev_info(dev,
		 "diag giu cfg: status=0x%08x mac=%pM bar0_vf=0x%08x%08x bar2_vf=0x%08x%08x dev_use=0x%x msix_tbl=0x%x\n",
		 ioread32(giu_win), buf,
		 ioread32(giu_win + 0x44), ioread32(giu_win + 0x40),
		 ioread32(giu_win + 0x4c), ioread32(giu_win + 0x48),
		 dus, ioread32(giu_win + 0x5c));
	if (dus + 16 > MV7080_GIU_WIN_SIZE)
		return;

	cmd_p = ioread32(giu_win + dus + 0);
	cmd_c = ioread32(giu_win + dus + 4);
	notif_p = ioread32(giu_win + dus + 8);
	notif_c = ioread32(giu_win + dus + 12);
	dev_info(dev, "diag giu rings: cmd prod=%u cons=%u, notif prod=%u cons=%u\n",
		 cmd_p, cmd_c, notif_p, notif_c);

	/* Read-only DQ rx/bp/tx prod+cons words, plus the ring phys addrs
	 * each queue was bound to via CC_PF_INGRESS_DATA_Q_ADD, so a BAR0
	 * hex dump at dus+4*idx can be cross-checked against these without
	 * guessing: if rx_p stays 0 while Port2 counters climb, the NPU
	 * never writes the host rx producer at the offset we gave it.
	 */
	if (mv->dq_txs_virt) {
		u32 tx_p, tx_c;

		for (i = 0; i < mv->dq_nq; i++) {
			struct mv7080_rxq *rq = &mv->dq_q[i];
			u32 rx_p, rx_c, bp_p, bp_c;

			rx_p = ioread32(giu_win + dus + 4 * rq->idx_rx);
			rx_c = ioread32(giu_win + dus + 4 * (rq->idx_rx + 1));
			bp_p = ioread32(giu_win + dus + 4 * rq->idx_bp);
			bp_c = ioread32(giu_win + dus + 4 * (rq->idx_bp + 1));
			dev_info(dev,
				 "diag dq q%u: rx p/c=%u/%u @dus+0x%x bp p/c=%u/%u @dus+0x%x rx_dma=%pad bp_dma=%pad\n",
				 i, rx_p, rx_c, 4 * rq->idx_rx, bp_p, bp_c,
				 4 * rq->idx_bp, &rq->rx_dma, &rq->bp_dma);
		}
		tx_p = ioread32(giu_win + dus + 4 * 6 /* MV7080_DQ_IDX_TX_PROD */);
		tx_c = ioread32(giu_win + dus + 4 * 7 /* MV7080_DQ_IDX_TX_PROD+1 */);
		dev_info(dev, "diag dq tx: p/c=%u/%u tx_dma=%pad\n",
			 tx_p, tx_c, &mv->dq_tx_dma);
	}

	if (notif_p == notif_c || !mv->giu_notif_ring_virt)
		return;
	n = min_t(u32, (notif_p - notif_c) % MV7080_GIU_RING_LEN,
		  MV7080_DIAG_NOTIF_MAX);
	for (i = 0; i < n; i++) {
		u32 idx = (notif_c + i) % MV7080_GIU_RING_LEN;

		print_hex_dump(KERN_INFO, "mv7080 diag notif: ", DUMP_PREFIX_OFFSET,
			       16, 1,
			       mv->giu_notif_ring_virt + idx * MV7080_GIU_DESC_SIZE,
			       16, false);
	}
}

/* Management command: one 64B cmd descriptor, producer index write, then poll the
 * notif ring for the response carrying our cmd_idx. Opt-in via mgmt_cmd_test. */
static bool mgmt_cmd_test;
module_param(mgmt_cmd_test, bool, 0444);
MODULE_PARM_DESC(mgmt_cmd_test, "Send CC_PF_MGMT_ECHO and CC_GET_CAPABILITIES on the giu mgmt ring once giu is ready (default off)");

#define MV7080_AC_PF_MANAGER		2
#define MV7080_CDT_PF			1
#define MV7080_CC_PF_MGMT_ECHO		9
#define MV7080_CC_GET_CAPABILITIES	30
#define MV7080_CMD_ID_NOTIFICATION	0xFFFF
#define MV7080_MGMT_DATA_LEN		56
#define MV7080_MGMT_TIMEOUT_MS		1000

struct mv7080_cmd_desc {
	__le16 cmd_idx;
	__le16 app_code;
	u8 cmd_code;
	u8 client_id;
	u8 client_type;
	u8 flags;	/* bits 6-7 buf_pos: 0 = single, bit 5 no_resp */
	u8 data[MV7080_MGMT_DATA_LEN];
} __packed;

#define MV7080_CMD_FLAG_NO_RESP		BIT(5)
#define MV7080_BUF_POS(f)		(((f) >> 6) & 3)
#define MV7080_BUF_POS_SINGLE		0
#define MV7080_BUF_POS_FIRST_MID	1
#define MV7080_BUF_POS_LAST		2
/* Responses are 105 B, i.e. two descriptors; the whole S/G set is consumed. */
#define MV7080_MGMT_RESP_LEN		(2 * MV7080_MGMT_DATA_LEN)

#define MV7080_CC_PF_INIT		1
#define MV7080_CC_PF_INIT_DONE		2
#define MV7080_CC_PF_EGRESS_TC_ADD	3
#define MV7080_CC_PF_EGRESS_DATA_Q_ADD	4
#define MV7080_CC_PF_INGRESS_TC_ADD	5
#define MV7080_CC_PF_INGRESS_DATA_Q_ADD	6
#define MV7080_CC_PF_ENABLE		7
#define MV7080_CC_PF_DISABLE		8
#define MV7080_NC_PF_LINK_CHANGE	1
#define MV7080_NC_PF_KEEP_ALIVE		2
#define MV7080_NC_PF_KEEP_ALIVE		2

/* Pop one (possibly multi-descriptor) notif-ring message. Mirrors
 * agnic_mgmt_notif_handle(): copy 56 B per descriptor until a SINGLE or
 * LAST buf_pos, then write the notif consumer index.
 */
static int mv7080_notif_pop(struct mv7080_dev *mv, u8 *buf, u16 *idx, u8 *code)
{
	void __iomem *giu_win = mv->bar0 + MV7080_GIU_WIN_OFFSET;
	u32 dus = ioread32(giu_win + MV7080_GIU_DEV_USE_SIZE_OFFSET);
	u32 np = ioread32(giu_win + dus + 8) % MV7080_GIU_RING_LEN;
	u32 nc = ioread32(giu_win + dus + 12) % MV7080_GIU_RING_LEN;
	int n = 0, pos;

	if (np == nc)
		return -ENODATA;
	rmb();
	do {
		struct mv7080_cmd_desc *d = mv->giu_notif_ring_virt +
					    nc * MV7080_GIU_DESC_SIZE;

		if (!n) {
			*idx = le16_to_cpu(d->cmd_idx);
			*code = d->cmd_code;
		}
		pos = MV7080_BUF_POS(d->flags);
		if (n < MV7080_MGMT_RESP_LEN / MV7080_MGMT_DATA_LEN)
			memcpy(buf + n * MV7080_MGMT_DATA_LEN, d->data,
			       MV7080_MGMT_DATA_LEN);
		n++;
		nc = (nc + 1) % MV7080_GIU_RING_LEN;
		if (pos == MV7080_BUF_POS_FIRST_MID &&
		    ioread32(giu_win + dus + 8) % MV7080_GIU_RING_LEN == nc)
			break;	/* truncated S/G message */
	} while (pos != MV7080_BUF_POS_SINGLE && pos != MV7080_BUF_POS_LAST);
	iowrite32(nc, giu_win + dus + 12);
	return n;
}

/* Keep-alive watchdog: every NC_PF_KEEP_ALIVE re-arms it; if none arrives in
 * AGNIC_KEEP_ALIVE_TIMEOUT s the interfaces are brought down from process context. */
#define MV7080_KEEP_ALIVE_TIMEOUT	10	/* s, AGNIC_KEEP_ALIVE_TIMEOUT */

static void mv7080_ka_wd_work(struct work_struct *work)
{
	struct mv7080_dev *mv = container_of(work, struct mv7080_dev, ka_wd_work);
	unsigned int i;

	rtnl_lock();
	for (i = 0; i < mv->nports; i++)
		dev_close(mv->port_ndev[i]);
	rtnl_unlock();
}

static void mv7080_ka_wd_timeout(struct timer_list *t)
{
	struct mv7080_dev *mv = container_of(t, struct mv7080_dev, ka_wd);

	dev_err(&mv->pdev->dev, "Keep alive watchdog timeout!!\n");
	schedule_work(&mv->ka_wd_work);
}

static void mv7080_ka_wd_start(struct mv7080_dev *mv)
{
	if (!(feature_enable & AGNIC_FEATURES_KEEP_ALIVE_EN) || mv->ka_wd_init)
		return;
	timer_setup(&mv->ka_wd, mv7080_ka_wd_timeout, 0);
	INIT_WORK(&mv->ka_wd_work, mv7080_ka_wd_work);
	mod_timer(&mv->ka_wd, jiffies + MV7080_KEEP_ALIVE_TIMEOUT * HZ);
	mv->ka_wd_init = true;
	dev_info(&mv->pdev->dev, "mgmt: keep-alive watchdog started (%us)\n",
		 MV7080_KEEP_ALIVE_TIMEOUT);
}

static void mv7080_ka_wd_stop(struct mv7080_dev *mv)
{
	if (!mv->ka_wd_init)
		return;
	timer_delete_sync(&mv->ka_wd);
	cancel_work_sync(&mv->ka_wd_work);
	mv->ka_wd_init = false;
}

/* Log and drop async notifications (link change / keep-alive). */
static void mv7080_notif_drain(struct mv7080_dev *mv)
{
	u8 buf[MV7080_MGMT_RESP_LEN];
	u16 idx;
	u8 code;

	while (mv7080_notif_pop(mv, buf, &idx, &code) > 0) {
		if (idx == MV7080_CMD_ID_NOTIFICATION &&
		    code == MV7080_NC_PF_LINK_CHANGE) {
			u32 st = get_unaligned_le32(buf);

			dev_info(&mv->pdev->dev, "mgmt: notif LINK_CHANGE link_status=%u\n", st);
			if (st && !mv->giu_link_up) {
				mv->giu_link_up_at = jiffies;
				mv->giu_link_nudge = true;
			}
			WRITE_ONCE(mv->giu_link_up, !!st);
		} else if (idx == MV7080_CMD_ID_NOTIFICATION &&
			 code == MV7080_NC_PF_KEEP_ALIVE) {
			/* Log the first, then a summary every 60s. */
			static unsigned long ka_last;
			static unsigned int ka_cnt;

			if (mv->ka_wd_init)
				mod_timer(&mv->ka_wd, jiffies + MV7080_KEEP_ALIVE_TIMEOUT * HZ);
			if (!ka_cnt++) {
				ka_last = jiffies;
				dev_info(&mv->pdev->dev, "mgmt: notif KEEP_ALIVE (first)\n");
			} else if (time_after(jiffies, ka_last + 60 * HZ)) {
				ka_last = jiffies;
				dev_info(&mv->pdev->dev, "mgmt: KEEP_ALIVE x%u total\n",
					 ka_cnt);
			}
		} else
			dev_info(&mv->pdev->dev, "mgmt: notif idx=0x%x code=%u data0=0x%02x (dropped)\n",
				 idx, code, buf[0]);
	}
}

static int mv7080_mgmt_cmd(struct mv7080_dev *mv, u8 code, const void *req,
			   unsigned int req_len, bool noresp, u8 *resp)
{
	struct device *dev = &mv->pdev->dev;
	void __iomem *giu_win = mv->bar0 + MV7080_GIU_WIN_OFFSET;
	u32 dus = ioread32(giu_win + MV7080_GIU_DEV_USE_SIZE_OFFSET);
	struct mv7080_cmd_desc *d;
	u32 prod, cons;
	u16 idx = ++mv->mgmt_cmd_idx;
	int t;

	if (req_len > MV7080_MGMT_DATA_LEN)
		return -EINVAL;
	if (!idx || idx == MV7080_CMD_ID_NOTIFICATION)
		idx = mv->mgmt_cmd_idx = 1;
	memset(resp, 0, MV7080_MGMT_RESP_LEN);
	prod = ioread32(giu_win + dus + 0);
	cons = ioread32(giu_win + dus + 4);
	if ((prod + 1) % MV7080_GIU_RING_LEN == cons % MV7080_GIU_RING_LEN)
		return -EBUSY;

	d = mv->giu_cmd_ring_virt + (prod % MV7080_GIU_RING_LEN) * MV7080_GIU_DESC_SIZE;
	memset(d, 0, sizeof(*d));
	d->cmd_idx = cpu_to_le16(idx);
	d->app_code = cpu_to_le16(MV7080_AC_PF_MANAGER);
	d->cmd_code = code;
	d->client_id = 0;
	d->client_type = MV7080_CDT_PF;
	if (noresp)
		d->flags |= MV7080_CMD_FLAG_NO_RESP;
	if (req)
		memcpy(d->data, req, req_len);
	wmb();
	iowrite32((prod + 1) % MV7080_GIU_RING_LEN, giu_win + dus + 0);
	if (noresp)
		return 0;

	for (t = 0; t < MV7080_MGMT_TIMEOUT_MS; t++) {
		u8 buf[MV7080_MGMT_RESP_LEN];
		u16 nidx;
		u8 ncode;
		int n = mv7080_notif_pop(mv, buf, &nidx, &ncode);

		if (n > 0) {
			if (nidx == idx) {
				memcpy(resp, buf, sizeof(buf));
				return resp[0] ? -EIO : 0;
			}
			dev_info(dev, "mgmt: other notif idx=0x%x code=%u data0=0x%02x (consumed)\n",
				 nidx, ncode, buf[0]);
			continue;
		}
		if (signal_pending(current))
			return -ERESTARTSYS;
		usleep_range(1000, 2000);
	}
	return -ETIMEDOUT;
}

static void mv7080_mgmt_selftest(struct mv7080_dev *mv)
{
	struct device *dev = &mv->pdev->dev;
	u8 resp[MV7080_MGMT_RESP_LEN];
	u32 flags, maxbuf;
	int ret;

	ret = mv7080_mgmt_cmd(mv, MV7080_CC_PF_MGMT_ECHO, NULL, 0, false, resp);
	dev_info(dev, "mgmt: CC_PF_MGMT_ECHO ret=%d status=0x%02x\n", ret, resp[0]);
	if (ret)
		return;

	ret = mv7080_mgmt_cmd(mv, MV7080_CC_GET_CAPABILITIES, NULL, 0, false, resp);
	flags = get_unaligned_le32(resp + 1);
	maxbuf = get_unaligned_le32(resp + 5);
	mv->dq_buf_sz = maxbuf;
	mv->dq_dma_engines = resp[9];
	dev_info(dev, "mgmt: CC_GET_CAPABILITIES ret=%d status=0x%02x flags=0x%x max_buf=%u egress_dma_engines=%u\n",
		 ret, resp[0], flags, maxbuf, resp[9]);
}

/* ---- data path arming: one TC, one Rx, one Tx queue, one buffer pool. Ring index
 * words follow the 4 mgmt words in the giu window: rx 4/5, tx 6/7, bp 8/9 (prod/cons). */
static unsigned int mgmt_init_test;
module_param(mgmt_init_test, uint, 0444);
MODULE_PARM_DESC(mgmt_init_test, "0=off, 1=INIT+queues+INIT_DONE, 2=also fill buffer pool and CC_PF_ENABLE, 3=also rx consume/refill and 1 tx test frame/s (needs mgmt_cmd_test=1)");

/* ring length 2048; pad = NET_SKB_PAD */
#define MV7080_DQ_RING_LEN	2048U
#define MV7080_DQ_PKT_PAD	64U
#define MV7080_DQ_BUF_ALLOC(mv)	((mv)->dq_buf_sz + MV7080_DQ_PKT_PAD)
#define MV7080_DQ_RXTX_DESC	32U
#define MV7080_DQ_BP_DESC	16U
#define MV7080_DQ_IDX_RX_PROD	4U
#define MV7080_DQ_IDX_TX_PROD	6U
#define MV7080_DQ_IDX_BP_PROD	8U
#define MV7080_DQ_TXTEST_LEN	64U
#define MV7080_DQ_BP_FILL	(MV7080_DQ_RING_LEN - 1U)	/* bpool buffers posted per rx queue */
#define MV7080_PF_STATS_PERIOD	(5 * HZ)	/* pf_stats debug log interval */
#define MV7080_DQ_RX_BUDGET	512U	/* max rx descriptors consumed per queue per poll */
#define MV7080_DQ_POLL_BUSY	max(1, HZ / 100)	/* fallback poll period; rx irqs kick the poll */
#define MV7080_DQ_POLL_IDLE	HZ		/* poll period when idle */
/* Host-side rx flow tracker record. Armada rx metadata carries no firmware flow
 * id/revision/sequence, so only the pport tag and the parsed tuple are kept.
 */
struct mv7080_rx_flow_track {
	bool used;
	bool tuple_valid;
	u16 tag;
	u64 frames;
	unsigned long last_seen;
	u8 family;
	u8 protocol;
	u8 src_addr[16];
	u8 dst_addr[16];
	u16 src_port;
	u16 dst_port;
	u8 src_mac[ETH_ALEN];
	u8 dst_mac[ETH_ALEN];
	u16 vlan;
};

#define MV7080_FT_DIAG_FLOWS	32
#define MV7080_FT_DIAG_RING	64
#define MV7080_FT_TRIG_MAX	16

#define MV7080_DQ_POLL_US_MIN	50
#define MV7080_DQ_POLL_US_MAX	100000

static unsigned int dq_poll_us;
module_param(dq_poll_us, uint, 0644);
MODULE_PARM_DESC(dq_poll_us, "Rx poll period while traffic is flowing, in microseconds (50..100000, rounded up to a jiffy); 0 = default (HZ/100; rx interrupts also trigger the poll)");

static unsigned long mv7080_dq_poll_busy(void)
{
	if (!dq_poll_us)
		return MV7080_DQ_POLL_BUSY;
	return max(1UL, usecs_to_jiffies(clamp(dq_poll_us, MV7080_DQ_POLL_US_MIN, MV7080_DQ_POLL_US_MAX)));
}
#define MV7080_CC_PF_SET_LOOPBACK	17
#define MV7080_CC_PF_PROMISC		14
#define MV7080_CC_PF_MC_PROMISC		15

static bool rx_promisc;
module_param(rx_promisc, bool, 0444);
MODULE_PARM_DESC(rx_promisc, "mgmt_init_test=3: force PF promisc+mc_promisc and per-port promisc on, in addition to the netdev flags (MTU/MAC/state/UC/MC sync always run on open)");

/* TXD flags (giu_nic_hw.h): single S/G entry, no csum offload, L3/L4 other */
#define MV7080_TXD_FLAGS_TEST	((3U << 28) | (2U << 26) | (2U << 24) | (1U << 15))

/* TXD flag fields as giu_nic_hw.h TXD_FLAGS_* (used by mv7080_txd_flags()) */
#define MV7080_TXD_L3_OFFSET_MASK	GENMASK(6, 0)
#define MV7080_TXD_IP_HDR_LEN_MASK	GENMASK(12, 8)
#define MV7080_TXD_GEN_L4_CSUM_NOT	BIT(14)
#define MV7080_TXD_GEN_IPV4_CSUM_DIS	BIT(15)
#define MV7080_TXD_L4_UDP		(1U << 24)
#define MV7080_TXD_L4_OTHER		(2U << 24)
#define MV7080_TXD_L3_IPV6		(1U << 26)
#define MV7080_TXD_L3_OTHER		(2U << 26)
#define MV7080_TXD_SG_SINGLE_ENTRY	(3U << 28)
#define MV7080_TX_START_Q_FREE_MIN	16	/* AGNIC_START_Q_FREE_MIN */

static bool dq_loopback;
module_param(dq_loopback, bool, 0444);
MODULE_PARM_DESC(dq_loopback, "mgmt_init_test=3: send CC_PF_SET_LOOPBACK(1) before the tx test");

#define MV7080_CC_PF_MTU		16
#define MV7080_CC_PF_MAC_ADDR		13
#define MV7080_CC_PF_GET_STATISTICS	11
#define MV7080_CC_PF_ADD_VLAN		18
#define MV7080_CC_PF_REMOVE_VLAN	19
#define MV7080_CC_PF_GET_GP_STATS	20
#define MV7080_CC_PF_GET_GP_QUEUE_STATS	21
/* Remaining command codes (not yet issued by this driver) */
#define MV7080_CC_PF_LINK_STATUS	10
#define MV7080_CC_PF_CLOSE		12
#define MV7080_CC_PF_MC_ADD_ADDR	22
#define MV7080_CC_PF_MC_REMOVE_ADDR	23
#define MV7080_CC_PF_MAC_FLUSH		24
#define MV7080_CC_PF_LINK_INFO		25
#define MV7080_CC_PF_PAUSE_SET		26
#define MV7080_CC_PF_PAUSE_GET		27
#define MV7080_CC_PF_PORT_RATE_LIMIT	28
#define MV7080_CC_PF_QUEUE_RATE_LIMIT	29

static unsigned int pf_mtu = 9216;
module_param(pf_mtu, uint, 0444);
static bool pf_mac = true;
module_param(pf_mac, bool, 0444);
MODULE_PARM_DESC(pf_mac, "mgmt_init_test>=2: send CC_PF_MAC_ADDR 00:01:02:03:04:05 before ENABLE; 0 = b9 behaviour");
MODULE_PARM_DESC(pf_mtu, "mgmt_init_test>=2: PF MTU (hw buf - overhead = 9216); PF_INIT mtu/mru = pf_mtu+18, CC_PF_MTU sent before ENABLE; 0 = b7 behaviour (1518, no CC_PF_MTU)");

static unsigned int rx_queues = 4;
module_param(rx_queues, uint, 0444);
MODULE_PARM_DESC(rx_queues, "mgmt_init_test>=1: ingress queues in TC0 (1-4); >1 enables 2-tuple RSS hash (num_qs_per_tc); default 4");

struct mv7080_bp_desc {
	__le64 buff_addr_phys;
	__le64 buff_cookie;
};

#define MV7080_DQ_TXSLOTS	64U
#define MV7080_DQ_TXSLOT_SZ	2048U
#define MV7080_PPORT_HLEN	2U	/* pport header: be16 port tag, then */
#define MV7080_PPORT_META	64U	/* 64 B custom metadata, then the frame */
#define MV7080_PPORT_TAGLEN	(MV7080_PPORT_HLEN + MV7080_PPORT_META)

static void mv7080_dq_free(struct mv7080_dev *mv)
{
	struct device *dev = &mv->pdev->dev;
	u32 i, q;

	for (q = 0; q < MV7080_DQ_MAXRXQ; q++) {
		struct mv7080_rxq *rq = &mv->dq_q[q];

		if (rq->bp_buf) {
			for (i = 0; i < MV7080_DQ_BP_FILL; i++) {
				if (!rq->bp_buf[i])
					continue;
				dma_unmap_single(dev, rq->bp_dma_arr[i], MV7080_DQ_BUF_ALLOC(mv),
						 DMA_FROM_DEVICE);
				kfree(rq->bp_buf[i]);
			}
			kfree(rq->bp_buf);
			kfree(rq->bp_dma_arr);
		}
		if (rq->rx_virt)
			dma_free_coherent(dev, MV7080_DQ_RING_LEN * MV7080_DQ_RXTX_DESC,
					  rq->rx_virt, rq->rx_dma);
		if (rq->bp_virt)
			dma_free_coherent(dev, MV7080_DQ_RING_LEN * MV7080_DQ_BP_DESC,
					  rq->bp_virt, rq->bp_dma);
		memset(rq, 0, sizeof(*rq));
	}
	if (mv->dq_txs_virt) {
		dma_free_coherent(dev, MV7080_DQ_TXSLOTS * MV7080_DQ_TXSLOT_SZ,
				  mv->dq_txs_virt, mv->dq_txs_dma);
		mv->dq_txs_virt = NULL;
	}
	if (mv->dq_tx_buf) {
		dma_unmap_single(dev, mv->dq_tx_buf_dma, MV7080_DQ_TXTEST_LEN,
				 DMA_TO_DEVICE);
		kfree(mv->dq_tx_buf);
		mv->dq_tx_buf = NULL;
	}
	if (mv->dq_tx_virt)
		dma_free_coherent(dev, MV7080_DQ_RING_LEN * MV7080_DQ_RXTX_DESC,
				  mv->dq_tx_virt, mv->dq_tx_dma);
	mv->dq_tx_virt = NULL;
	for (q = 1; q < MV7080_DQ_MAXRXQ; q++) {
		if (mv->dq_txx_virt[q])
			dma_free_coherent(dev, MV7080_DQ_RING_LEN * MV7080_DQ_RXTX_DESC,
					  mv->dq_txx_virt[q], mv->dq_txx_dma[q]);
		mv->dq_txx_virt[q] = NULL;
	}
}

static bool mv7080_port_rx(struct mv7080_dev *mv, const u8 *pkt, u16 len,
			   unsigned int qn, u32 hash);

/* Stage 3: consume rx descriptors, hand the buffer back to the bpool. */
static void mv7080_dq_rx(struct mv7080_dev *mv, struct mv7080_rxq *rq,
			 unsigned int qn, void __iomem *giu_win, u32 dus)
{
	u32 prod = ioread32(giu_win + dus + 4 * rq->idx_rx);
	struct mv7080_bp_desc *bp = rq->bp_virt;
	u32 n = 0;

	while (rq->rx_cons != prod && n < MV7080_DQ_RX_BUDGET) {
		u8 *d = rq->rx_virt + rq->rx_cons * MV7080_DQ_RXTX_DESC;
		u64 cookie = get_unaligned_le64(d + MV7080_DESC_COOKIE);
		u16 len = get_unaligned_le16(d + MV7080_DESC_BYTE_CNT);

		if (cookie >= 1 && cookie < MV7080_DQ_RING_LEN &&
		    rq->bp_buf[cookie - 1]) {
			u32 i = cookie - 1;

			dma_sync_single_for_cpu(&mv->pdev->dev, rq->bp_dma_arr[i],
						MV7080_DQ_BUF_ALLOC(mv), DMA_FROM_DEVICE);
			if (rq->rx_pkts < 8) {
				dev_info(&mv->pdev->dev, "mgmt: rxq%u pkt len=%u\n", qn, len);
				print_hex_dump(KERN_INFO, "mv7080 rx pkt: ",
					       DUMP_PREFIX_OFFSET, 16, 1,
					       (u8 *)rq->bp_buf[i] + MV7080_DQ_PKT_PAD + d[MV7080_DESC_PKT_OFFSET],
					       min_t(u16, len, 96), false);
			}
			/* data at pkt_offset pad + rx_desc.pkt_offset (byte 4), tag first */
			mv7080_port_rx(mv, (u8 *)rq->bp_buf[i] + MV7080_DQ_PKT_PAD + d[MV7080_DESC_PKT_OFFSET], len,
				       qn, get_unaligned_le32(d + MV7080_DESC_HASHKEY));
			dma_sync_single_for_device(&mv->pdev->dev, rq->bp_dma_arr[i],
						   MV7080_DQ_BUF_ALLOC(mv), DMA_FROM_DEVICE);
			bp[rq->bp_prod].buff_addr_phys = cpu_to_le64(rq->bp_dma_arr[i] + MV7080_DQ_PKT_PAD);
			bp[rq->bp_prod].buff_cookie = cpu_to_le64(cookie);
			rq->bp_prod = (rq->bp_prod + 1) % MV7080_DQ_RING_LEN;
		} else {
			dev_warn(&mv->pdev->dev, "mgmt: rxq%u desc %u bad cookie 0x%llx\n",
				 qn, rq->rx_cons, cookie);
		}
		rq->rx_pkts++;
		rq->rx_cons = (rq->rx_cons + 1) % MV7080_DQ_RING_LEN;
		n++;
	}
	if (n) {
		wmb();
		iowrite32(rq->bp_prod, giu_win + dus + 4 * rq->idx_bp);
		iowrite32(rq->rx_cons, giu_win + dus + 4 * (rq->idx_rx + 1));
	}
}

static u32 mv7080_dq_rx_total(struct mv7080_dev *mv)
{
	u32 q, n = 0;

	for (q = 0; q < mv->dq_nq; q++)
		n += mv->dq_q[q].rx_pkts;
	return n;
}

/* Stage 3: queue the single reusable test frame on the egress ring. */
static void mv7080_dq_tx(struct mv7080_dev *mv, void __iomem *giu_win, u32 dus)
{
	u32 cons = ioread32(giu_win + dus + 4 * (MV7080_DQ_IDX_TX_PROD + 1));
	u8 *d;

	if (((mv->dq_tx_prod + 1) % MV7080_DQ_RING_LEN) == cons)
		return;
	d = mv->dq_tx_virt + mv->dq_tx_prod * MV7080_DQ_RXTX_DESC;
	memset(d, 0, MV7080_DQ_RXTX_DESC);
	put_unaligned_le32(MV7080_TXD_FLAGS_TEST, d + 0);
	put_unaligned_le16(MV7080_DQ_TXTEST_LEN, d + 6);
	put_unaligned_le64(mv->dq_tx_buf_dma, d + 0x10);
	put_unaligned_le64(mv->dq_tx_prod + 1, d + 0x18);
	mv->dq_tx_prod = (mv->dq_tx_prod + 1) % MV7080_DQ_RING_LEN;
	wmb();
	iowrite32(mv->dq_tx_prod, giu_win + dus + 4 * MV7080_DQ_IDX_TX_PROD);
	mv->dq_tx_pkts++;
}

/* The tx ring is shared by every mvpN: stop/wake all their queues together
 * (wake once free slots > START_Q_FREE_MIN). */
static void mv7080_tx_stop_all(struct mv7080_dev *mv)
{
	unsigned int i;

	for (i = 0; i < mv->nports; i++)
		netif_stop_queue(mv->port_ndev[i]);
}

static void mv7080_tx_wake_check(struct mv7080_dev *mv, void __iomem *giu_win, u32 dus)
{
	unsigned long flags;
	u32 cons, used;
	unsigned int i;

	spin_lock_irqsave(&mv->dq_tx_lock, flags);
	cons = ioread32(giu_win + dus + 4 * (MV7080_DQ_IDX_TX_PROD + 1));
	used = (mv->dq_tx_prod + MV7080_DQ_RING_LEN - cons) % MV7080_DQ_RING_LEN;
	spin_unlock_irqrestore(&mv->dq_tx_lock, flags);
	if (used >= MV7080_DQ_TXSLOTS - MV7080_TX_START_Q_FREE_MIN)
		return;
	for (i = 0; i < mv->nports; i++)
		if (netif_queue_stopped(mv->port_ndev[i]))
			netif_wake_queue(mv->port_ndev[i]);
}

/* -1 (default): hash type none for one queue, otherwise rss_mode + 1
 * (rss_mode 0 = 2-tuple, 1 = 5-tuple). 0/1/2 force the value. */
static int rx_hash = -1;
module_param(rx_hash, int, 0444);
MODULE_PARM_DESC(rx_hash, "mgmt_init_test>=1: CC_PF_INGRESS_TC_ADD hash_type 0=none 1=2-tuple 2=5-tuple; default -1 = auto (none with 1 queue, else rss_mode+1: 2-tuple)");

static bool pf_stats;
module_param(pf_stats, bool, 0444);
MODULE_PARM_DESC(pf_stats, "DO NOT ENABLE: CC_PF_GET_STATISTICS wedges the NPU mgmt ring (b14: cmd cons stuck at 18, nwa never ready); every ~5s log NPU-side PF counters (CC_PF_GET_STATISTICS/GP_STATS/GP_QUEUE_STATS) as raw hex to show where an ingress frame is dropped");

/* Read-only NPU view of the PF (rx_bm/early/fifo/cls drops, gp rx/fullq, per-queue
 * packets). Reply layout is giu_nic_hw.h; logged raw (resp[0]=status, then union).
 */
static void mv7080_pf_stats_log(struct mv7080_dev *mv)
{
	u8 resp[MV7080_MGMT_RESP_LEN];
	u8 req[4];
	u32 q;
	int r;

	if (!pf_stats || !mv->dq_enabled || time_before(jiffies, mv->pf_stats_next))
		return;
	mv->pf_stats_next = jiffies + MV7080_PF_STATS_PERIOD;
	req[0] = 0;
	memset(resp, 0, sizeof(resp));
	r = mv7080_mgmt_cmd(mv, MV7080_CC_PF_GET_STATISTICS, req, 1, false, resp);
	dev_info(&mv->pdev->dev, "pfstats: STATISTICS r=%d %*phN\n", r, 56, resp);
	if (r == -ETIMEDOUT) {
		pf_stats = false;
		dev_warn(&mv->pdev->dev, "pfstats: target does not answer, disabled\n");
		return;
	}
	memset(resp, 0, sizeof(resp));
	r = mv7080_mgmt_cmd(mv, MV7080_CC_PF_GET_GP_STATS, NULL, 0, false, resp);
	dev_info(&mv->pdev->dev, "pfstats: GP_STATS r=%d %*phN\n", r, 32, resp);
	for (q = 0; q < mv->dq_nq; q++) {
		req[0] = 0;	/* out=0 (ingress) */
		req[1] = 0;	/* tc */
		req[2] = q;
		req[3] = 0;
		memset(resp, 0, sizeof(resp));
		r = mv7080_mgmt_cmd(mv, MV7080_CC_PF_GET_GP_QUEUE_STATS, req, 4, false, resp);
		dev_info(&mv->pdev->dev, "pfstats: QSTATS in q%u r=%d %*phN\n", q, r, 16, resp);
	}
	req[0] = 1;
	req[2] = 0;
	memset(resp, 0, sizeof(resp));
	r = mv7080_mgmt_cmd(mv, MV7080_CC_PF_GET_GP_QUEUE_STATS, req, 4, false, resp);
	dev_info(&mv->pdev->dev, "pfstats: QSTATS out q0 r=%d %*phN\n", r, 16, resp);
}

/* Own poller (independent of the nwa work, which gives up after 900 polls):
 * drains LINK_CHANGE/KEEP_ALIVE and reports ring index changes. Stage 1-2
 * only peek at rx; stage 3 consumes rx and sends one tx test frame/s.
 */
static void mv7080_nwa_evt_drain(struct mv7080_dev *mv, void __iomem *nwa_win);

static void mv7080_dq_poll(struct work_struct *work)
{
	struct mv7080_dev *mv = container_of(to_delayed_work(work),
					      struct mv7080_dev, dq_poll_work);
	void __iomem *giu_win = mv->bar0 + MV7080_GIU_WIN_OFFSET;
	u32 dus = ioread32(giu_win + MV7080_GIU_DEV_USE_SIZE_OFFSET);
	u32 w[6], sig = 0, i, q;
	bool traffic = mgmt_init_test >= 3 && mv->dq_tx_buf && mv->dq_enabled;

	if (!mv->dq_poll_active)
		return;
	mv7080_notif_drain(mv);

	/* The NPU brings giu-0 up after it sends link-up: re-publish each
	 * bpool producer index so it sees the full pool once its side is live.
	 */
	if (mv->dq_enabled && mv->giu_link_nudge) {
		mv->giu_link_nudge = false;
		for (q = 0; q < mv->dq_nq; q++)
			iowrite32(mv->dq_q[q].bp_prod,
				  giu_win + dus + 4 * mv->dq_q[q].idx_bp);
		dev_info(&mv->pdev->dev, "mgmt: giu link-up, bpool producer indices re-published\n");
	}

	/* Periodic evidence (30s x20) of whether the NPU ever consumes bpool/posts rx */
	if (mv->dq_enabled && mv->rxdiag_cnt < 20 &&
	    time_after_eq(jiffies, mv->rxdiag_next)) {
		mv->rxdiag_next = jiffies + 30 * HZ;
		mv->rxdiag_cnt++;
		dev_info(&mv->pdev->dev,
			 "rxdiag#%u: link_up=%d nwa_ready=%d rx_total=%u notif p/c=%u/%u",
			 mv->rxdiag_cnt, mv->giu_link_up, mv->nwa_ready,
			 mv7080_dq_rx_total(mv),
			 ioread32(giu_win + dus + 8), ioread32(giu_win + dus + 12));
		for (q = 0; q < mv->dq_nq; q++) {
			struct mv7080_rxq *rq = &mv->dq_q[q];

			dev_info(&mv->pdev->dev,
				 "rxdiag#%u: q%u rx p/c=%u/%u bp p/c=%u/%u",
				 mv->rxdiag_cnt, q,
				 ioread32(giu_win + dus + 4 * rq->idx_rx),
				 ioread32(giu_win + dus + 4 * (rq->idx_rx + 1)),
				 ioread32(giu_win + dus + 4 * rq->idx_bp),
				 ioread32(giu_win + dus + 4 * (rq->idx_bp + 1)));
		}
	}
	if (traffic) {
		for (q = 0; q < mv->dq_nq; q++)
			mv7080_dq_rx(mv, &mv->dq_q[q], q, giu_win, dus);
		mv7080_tx_wake_check(mv, giu_win, dus);
		/* dq_last_sig doubles as the tx tick counter in stage 3 */
		if (!(++mv->dq_last_sig % 10) && !mv->nports)
			mv7080_dq_tx(mv, giu_win, dus);
	}
	for (i = 0; i < 6; i++) {
		w[i] = ioread32(giu_win + dus + 4 * (MV7080_DQ_IDX_RX_PROD + i));
		sig = sig * 31 + w[i];
	}
	for (q = 1; q < mv->dq_nq; q++) {
		sig = sig * 31 + ioread32(giu_win + dus + 4 * mv->dq_q[q].idx_rx);
		sig = sig * 31 + ioread32(giu_win + dus + 4 * mv->dq_q[q].idx_bp);
	}
	if (traffic) {
		static u32 last_sig;

		/* per-change ring lines cost ~50 ms each on a serial console */
		if (sig != last_sig && (dbg_ring_log || debug >= 16)) {
			last_sig = sig;
			dev_info(&mv->pdev->dev,
				 "mgmt: rings rx p/c=%u/%u tx p/c=%u/%u bp p/c=%u/%u (rx %u, tx %u pkts)\n",
				 w[0], w[1], w[2], w[3], w[4], w[5],
				 mv7080_dq_rx_total(mv), mv->dq_tx_pkts);
			for (q = 1; q < mv->dq_nq; q++) {
				struct mv7080_rxq *rq = &mv->dq_q[q];

				dev_info(&mv->pdev->dev,
					 "mgmt: rxq%u p/c=%u/%u bp p/c=%u/%u\n", q,
					 ioread32(giu_win + dus + 4 * rq->idx_rx),
					 ioread32(giu_win + dus + 4 * (rq->idx_rx + 1)),
					 ioread32(giu_win + dus + 4 * rq->idx_bp),
					 ioread32(giu_win + dus + 4 * (rq->idx_bp + 1)));
			}
		}
	} else if (sig != mv->dq_last_sig) {
		mv->dq_last_sig = sig;
		dev_info(&mv->pdev->dev,
			 "mgmt: rings rx p/c=%u/%u tx p/c=%u/%u bp p/c=%u/%u\n",
			 w[0], w[1], w[2], w[3], w[4], w[5]);
		if (w[0] != w[1] && mv->dq_q[0].rx_virt)
			print_hex_dump(KERN_INFO, "mv7080 rx desc: ", DUMP_PREFIX_OFFSET,
				       16, 4,
				       mv->dq_q[0].rx_virt + (w[1] % MV7080_DQ_RING_LEN) *
				       MV7080_DQ_RXTX_DESC, MV7080_DQ_RXTX_DESC, false);
	}
	if (READ_ONCE(mv->nwa_ready))
		mv7080_nwa_evt_drain(mv, mv->bar0 + MV7080_NWA_WIN_OFFSET);
	mv7080_pf_stats_log(mv);
	schedule_delayed_work(&mv->dq_poll_work, traffic ? mv7080_dq_poll_busy() : MV7080_DQ_POLL_IDLE);
}

static void mv7080_pf_set_rx_mode(struct mv7080_dev *mv);

static int mv7080_dq_cmd(struct mv7080_dev *mv, const char *name, u8 code,
			 const void *req, unsigned int len, u8 *resp)
{
	int ret = mv7080_mgmt_cmd(mv, code, req, len, false, resp);

	dev_info(&mv->pdev->dev, "mgmt: %s ret=%d status=0x%02x\n", name, ret, resp[0]);
	/* agnic_mgmt_command_send / resp_process wording, for log comparison */
	if (ret == -ERESTARTSYS)
		dev_warn(&mv->pdev->dev, "agnic: Warn: Interrupt while waiting for command %d completion.\n", code);
	else if (ret == -ETIMEDOUT)
		dev_err(&mv->pdev->dev, "agnic: Error: Timeout while waiting for command %d completion.\n", code);
	else if (ret == -EIO)
		dev_err(&mv->pdev->dev, "agnic: Error: notification failure (err %d cmd_code %d).\n",
			resp[0], code);
	else if (ret == -EBUSY)
		dev_err(&mv->pdev->dev, "agnic: Error: mgmt command send failed\n");
	if (ret == -ETIMEDOUT || ret == -EIO || ret == -ERESTARTSYS)
		dev_err(&mv->pdev->dev, "agnic: Error: mgmt command receive failed\n");
	return ret;
}

static void mv7080_dq_setup(struct mv7080_dev *mv)
{
	struct device *dev = &mv->pdev->dev;
	void __iomem *giu_win = mv->bar0 + MV7080_GIU_WIN_OFFSET;
	u32 dus = ioread32(giu_win + MV7080_GIU_DEV_USE_SIZE_OFFSET);
	u8 resp[MV7080_MGMT_RESP_LEN];
	u8 req[MV7080_MGMT_DATA_LEN];
	struct mv7080_bp_desc *bp;
	struct cpumask avail;
	u32 i, q, nq;
	int ret;

	/* agnic num_qs_per_tc, when set, overrides rx_queues */
	nq = clamp(num_qs_per_tc > 0 ? (u32)num_qs_per_tc : rx_queues, 1U, MV7080_DQ_MAXRXQ);
	if (num_tcs != 1)
		dev_warn(dev, "mgmt: num_tcs=%d unsupported, using 1 TC\n", num_tcs);
	if (mv7080_avail_cpus(&avail)) {
		dev_warn(dev, "mgmt: cpu_mask 0x%lx is not a subset of the online cpus, using all\n",
			 cpu_mask);
		cpumask_copy(&avail, cpu_online_mask);
	}
	/* as agnic: queues per TC cannot exceed the available cpus */
	if (nq > cpumask_weight(&avail)) {
		dev_warn(dev, "mgmt: queues per TC (%u) > available cpus, reducing to %u\n",
			 nq, cpumask_weight(&avail));
		nq = cpumask_weight(&avail);
	}
	/* agnic_buf_sz_config minimum: MTU + eth + 2 VLAN + pport tag + custom meta; warn only */
	if (mv->dq_buf_sz < ETH_DATA_LEN + ETH_HLEN + 2 * VLAN_HLEN + MV7080_PPORT_TAGLEN)
		dev_warn(dev, "agnic: supported buf_size:%u too small\n", mv->dq_buf_sz);
	/* q0 keeps words 4/5 (rx) and 8/9 (bp); extra queues use 4 words each from 10 */
	if (!mv->dq_buf_sz || dus + 4 * (10 + 6 * (nq - 1)) > MV7080_GIU_WIN_SIZE)
		return;

	mv->dq_nq = nq;
	for (q = 0; q < nq; q++) {
		struct mv7080_rxq *rq = &mv->dq_q[q];

		rq->idx_rx = q ? 10 + 4 * (q - 1) : MV7080_DQ_IDX_RX_PROD;
		rq->idx_bp = q ? 12 + 4 * (q - 1) : MV7080_DQ_IDX_BP_PROD;
		rq->rx_virt = dma_alloc_coherent(dev, MV7080_DQ_RING_LEN * MV7080_DQ_RXTX_DESC,
						 &rq->rx_dma, GFP_KERNEL);
		rq->bp_virt = dma_alloc_coherent(dev, MV7080_DQ_RING_LEN * MV7080_DQ_BP_DESC,
						 &rq->bp_dma, GFP_KERNEL);
		if (!rq->rx_virt || !rq->bp_virt) {
			dev_err(dev, "mgmt: data ring allocation failed\n");
			goto fail;
		}
	}
	mv->dq_tx_virt = dma_alloc_coherent(dev, MV7080_DQ_RING_LEN * MV7080_DQ_RXTX_DESC,
					    &mv->dq_tx_dma, GFP_KERNEL);
	if (!mv->dq_tx_virt) {
		dev_err(dev, "mgmt: data ring allocation failed\n");
		goto fail;
	}
	for (q = 1; q < nq; q++) {
		mv->dq_txx_virt[q] = dma_alloc_coherent(dev,
							MV7080_DQ_RING_LEN * MV7080_DQ_RXTX_DESC,
							&mv->dq_txx_dma[q], GFP_KERNEL);
		if (!mv->dq_txx_virt[q]) {
			dev_err(dev, "mgmt: data ring allocation failed\n");
			goto fail;
		}
	}
	for (i = 4; i < 10 + 6 * (nq - 1); i++)
		iowrite32(0, giu_win + dus + 4 * i);

	/* CC_PF_INIT: 1 TC each way, mtu/mru = mtu+ETH_HLEN+FCS, or 1518 when pf_mtu=0 */
	memset(req, 0, sizeof(req));
	put_unaligned_le32(1, req + 0);
	put_unaligned_le32(1, req + 4);
	put_unaligned_le16(pf_mtu ? pf_mtu + 18 : 1518, req + 8);
	put_unaligned_le16(pf_mtu ? pf_mtu + 18 : 1518, req + 10);
	req[12] = 1;
	if (mv7080_dq_cmd(mv, "CC_PF_INIT", MV7080_CC_PF_INIT, req, 13, resp))
		goto fail;

	/* CC_PF_INGRESS_TC_ADD: tc=0 num_queues=nq pkt_offset=0; hash 2-tuple
	 * when nq > 1, none otherwise (giu_nic.c agnic_config_hw_queues)
	 */
	memset(req, 0, sizeof(req));
	put_unaligned_le32(0, req + 0);
	put_unaligned_le32(nq, req + 4);
	if (rx_hash >= 0 && rx_hash <= 2) {
		req[12] = rx_hash;
	} else if (nq > 1) {
		/* agnic: rss_mode + ING_HASH_TYPE_2_TUPLE, valid range 0..1 */
		if (rss_mode < 0 || rss_mode > 1) {
			dev_warn(dev, "mgmt: rss_mode %d not in [0-1], using 0 (2-tuple)\n", rss_mode);
			req[12] = 1;
		} else {
			req[12] = rss_mode + 1;
		}
	}
	dev_info(dev, "mgmt: ingress TC0 queues=%u hash_type=%u (rss_mode=%d rx_hash=%d)\n",
		 nq, req[12], rss_mode, rx_hash);
	if (mv7080_dq_cmd(mv, "CC_PF_INGRESS_TC_ADD", MV7080_CC_PF_INGRESS_TC_ADD,
			  req, 13, resp))
		goto fail;

	/* CC_PF_INGRESS_DATA_Q_ADD: rx ring + bpool ring, one per queue */
	for (q = 0; q < nq; q++) {
		struct mv7080_rxq *rq = &mv->dq_q[q];

		memset(req, 0, sizeof(req));
		put_unaligned_le64(rq->rx_dma, req + 0);
		put_unaligned_le32(dus + 4 * rq->idx_rx, req + 8);
		put_unaligned_le32(dus + 4 * (rq->idx_rx + 1), req + 12);
		put_unaligned_le64(rq->bp_dma, req + 16);
		put_unaligned_le32(dus + 4 * rq->idx_bp, req + 24);
		put_unaligned_le32(dus + 4 * (rq->idx_bp + 1), req + 28);
		put_unaligned_le32(MV7080_DQ_RING_LEN, req + 32);
		/* msix_id of the rx queue's giu-dbN vector (1..4) */
		put_unaligned_le32(mv->rxq_irq[q] ? q + 1 : 0, req + 36);
		put_unaligned_le32(0, req + 40);	/* tc */
		put_unaligned_le32(mv->dq_buf_sz, req + 44);
		if (mv7080_dq_cmd(mv, "CC_PF_INGRESS_DATA_Q_ADD",
				  MV7080_CC_PF_INGRESS_DATA_Q_ADD, req, 48, resp))
			goto fail;
	}

	/* CC_PF_EGRESS_TC_ADD: tc=0, num_queues = per_dma = num_qs_per_tc */
	memset(req, 0, sizeof(req));
	put_unaligned_le32(0, req + 0);
	put_unaligned_le32(nq, req + 4);
	put_unaligned_le32(nq, req + 8);
	if (mv7080_dq_cmd(mv, "CC_PF_EGRESS_TC_ADD", MV7080_CC_PF_EGRESS_TC_ADD,
			  req, 12, resp))
		goto fail;

	/* CC_PF_EGRESS_DATA_Q_ADD: tx ring */
	memset(req, 0, sizeof(req));
	put_unaligned_le64(mv->dq_tx_dma, req + 0);
	put_unaligned_le32(dus + 4 * MV7080_DQ_IDX_TX_PROD, req + 8);
	put_unaligned_le32(dus + 4 * (MV7080_DQ_IDX_TX_PROD + 1), req + 12);
	put_unaligned_le32(MV7080_DQ_RING_LEN, req + 16);
	put_unaligned_le32(0, req + 20);	/* wrr weight */
	put_unaligned_le32(0, req + 24);	/* tc */
	put_unaligned_le32(0, req + 28);	/* msix_id */
	if (mv7080_dq_cmd(mv, "CC_PF_EGRESS_DATA_Q_ADD", MV7080_CC_PF_EGRESS_DATA_Q_ADD,
			  req, 32, resp))
		goto fail;
	/* egress queues 1..nq-1: index words follow the rx/bp words */
	for (q = 1; q < nq; q++) {
		u32 idx = 10 + 4 * (nq - 1) + 2 * (q - 1);

		memset(req, 0, sizeof(req));
		put_unaligned_le64(mv->dq_txx_dma[q], req + 0);
		put_unaligned_le32(dus + 4 * idx, req + 8);
		put_unaligned_le32(dus + 4 * (idx + 1), req + 12);
		put_unaligned_le32(MV7080_DQ_RING_LEN, req + 16);
		if (mv7080_dq_cmd(mv, "CC_PF_EGRESS_DATA_Q_ADD",
				  MV7080_CC_PF_EGRESS_DATA_Q_ADD, req, 32, resp))
			goto fail;
	}

	if (mv7080_dq_cmd(mv, "CC_PF_INIT_DONE", MV7080_CC_PF_INIT_DONE, NULL, 0, resp))
		goto fail;
	dev_info(dev, "mgmt: queues configured (%u rx queue(s); rx/tx/bp %u entries each)\n",
		 nq, MV7080_DQ_RING_LEN);

	if (mgmt_init_test < 2)
		return;

	/* the rx mode is set here (before MTU, buffers and ENABLE) and again on every mvpN open/stop */
	mv->pf_rx_ready = true;
	mv7080_pf_set_rx_mode(mv);

	/* agnic_change_mtu: CC_PF_MTU before buffers are posted and ENABLE */
	if (pf_mtu) {
		put_unaligned_le32(pf_mtu, req);
		mv7080_dq_cmd(mv, "CC_PF_MTU", MV7080_CC_PF_MTU, req, 4, resp);
	}

	/* host PF MAC (00:01:02:03:04:05) */
	if (pf_mac) {
		static const u8 pf_mac_addr[6] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05 };

		memcpy(req, pf_mac_addr, 6);
		mv7080_dq_cmd(mv, "CC_PF_MAC_ADDR", MV7080_CC_PF_MAC_ADDR, req, 6, resp);
	}

	/* Populate each buffer pool after INIT_DONE */
	for (q = 0; q < nq; q++) {
		struct mv7080_rxq *rq = &mv->dq_q[q];

		rq->bp_buf = kcalloc(MV7080_DQ_RING_LEN, sizeof(void *), GFP_KERNEL);
		rq->bp_dma_arr = kcalloc(MV7080_DQ_RING_LEN, sizeof(dma_addr_t), GFP_KERNEL);
		if (!rq->bp_buf || !rq->bp_dma_arr)
			goto fail;
		bp = rq->bp_virt;
		for (i = 0; i < MV7080_DQ_BP_FILL; i++) {
			void *b = kmalloc(MV7080_DQ_BUF_ALLOC(mv), GFP_KERNEL);
			dma_addr_t a;

			if (!b)
				goto fail;
			a = dma_map_single(dev, b, MV7080_DQ_BUF_ALLOC(mv), DMA_FROM_DEVICE);
			if (dma_mapping_error(dev, a)) {
				kfree(b);
				goto fail;
			}
			rq->bp_buf[i] = b;
			rq->bp_dma_arr[i] = a;
			bp[i].buff_addr_phys = cpu_to_le64(a + MV7080_DQ_PKT_PAD);
			bp[i].buff_cookie = cpu_to_le64(i + 1);
		}
		wmb();
		iowrite32(0, giu_win + dus + 4 * (rq->idx_bp + 1));
		iowrite32(MV7080_DQ_BP_FILL, giu_win + dus + 4 * rq->idx_bp);
		rq->rx_cons = 0;
		rq->bp_prod = MV7080_DQ_BP_FILL;
		dev_info(dev, "mgmt: rxq%u bpool filled with %u x %u B buffers\n",
			 q, MV7080_DQ_BP_FILL, mv->dq_buf_sz);
	}

	ret = mv7080_dq_cmd(mv, "CC_PF_ENABLE", MV7080_CC_PF_ENABLE, NULL, 0, resp);
	if (ret)
		return;
	mv->dq_enabled = true;
	/* fixed text, kept for comparing logs; we run 1 tx queue */
	dev_info(dev, "agnic: Multiqueue %s: Rx Queue count = %u, Tx Queue count = %u\n",
		 nq > 1 ? "Enabled" : "Disabled", nq, nq);
	dev_info(dev, "agnic: Multiqueue DMA %s: DMA count = %u\n",
		 mv->dq_dma_engines > 1 ? "Enabled" : "Disabled", mv->dq_dma_engines);
	if (mgmt_init_test < 3)
		return;

	mv->dq_tx_prod = 0;
	mv->dq_tx_buf = kzalloc(MV7080_DQ_TXTEST_LEN, GFP_KERNEL);
	if (mv->dq_tx_buf) {
		u8 *f = mv->dq_tx_buf;

		memset(f, 0xff, 6);			/* dst: broadcast */
		f[6] = 0x02; f[7] = 0x4d; f[8] = 0x56; f[9] = 0x70; f[10] = 0x80; f[11] = 0x01;
		f[12] = 0x88; f[13] = 0xb5;		/* local experimental ethertype */
		memcpy(f + 14, "mv7080 tx test", 14);
		mv->dq_tx_buf_dma = dma_map_single(dev, f, MV7080_DQ_TXTEST_LEN,
						   DMA_TO_DEVICE);
		if (dma_mapping_error(dev, mv->dq_tx_buf_dma)) {
			kfree(mv->dq_tx_buf);
			mv->dq_tx_buf = NULL;
		}
	}
	if (!mv->dq_tx_buf) {
		dev_err(dev, "mgmt: tx test buffer failed\n");
		return;
	}
	mv->dq_txs_virt = dma_alloc_coherent(dev, MV7080_DQ_TXSLOTS * MV7080_DQ_TXSLOT_SZ,
					     &mv->dq_txs_dma, GFP_KERNEL);
	if (!mv->dq_txs_virt)
		dev_warn(dev, "mgmt: tx slot alloc failed, port tx disabled\n");
	if (dq_loopback) {
		req[0] = 1;
		mv7080_dq_cmd(mv, "CC_PF_SET_LOOPBACK", MV7080_CC_PF_SET_LOOPBACK,
			      req, 1, resp);
	}
	dev_info(dev, "mgmt: stage 3 traffic test armed (loopback=%d)\n", dq_loopback);
	return;
fail:
	dev_err(dev, "mgmt: data path arming aborted\n");
	mv7080_dq_free(mv);
}

static void mv7080_dq_teardown(struct mv7080_dev *mv)
{
	u8 resp[MV7080_MGMT_RESP_LEN];

	mv->dq_poll_active = false;
	cancel_delayed_work_sync(&mv->dq_poll_work);
	if (mv->dq_enabled) {
		mv7080_mgmt_cmd(mv, MV7080_CC_PF_DISABLE, NULL, 0, true, resp);
		msleep(100);
		mv->dq_enabled = false;
	}
	mv7080_dq_free(mv);
}

/* NWA mailbox (struct nwa_regs): command mailbox at nwa+cmd_offs,
 * request/reply handshake via req_ctl/rcv_ctl. */
#define MV7080_NWA_REG_CMD_OFFS		0x04U
#define MV7080_NWA_REG_CMD_LEN		0x08U
#define MV7080_NWA_REG_EVT_OFFS		0x0cU
#define MV7080_NWA_REG_EVT_LEN		0x10U
#define MV7080_NWA_REG_EVT_RD_IDX	0x28U
#define MV7080_NWA_REG_EVT_WR_IDX	0x2cU
#define MV7080_NWA_REG_REQ_CTL		0x18U
#define MV7080_NWA_REG_REQ_LEN		0x1cU
#define MV7080_NWA_REG_RCV_CTL		0x20U
#define MV7080_NWA_REG_RCV_LEN		0x24U
#define MV7080_NWA_F_REQ_SENT		1U
#define MV7080_NWA_F_REPL_RCVD		2U
#define MV7080_NWA_F_REPL_SENT		1U
#define MV7080_NWA_MSG_SWITCH_INIT	1U
#define MV7080_NWA_MSG_PORT_ATTR_SET	3U
#define MV7080_NWA_MSG_PORT_ATTR_GET	4U
#define MV7080_NWA_MSG_ALL_COMB_PORT_INFO 69U
#define MV7080_NWA_ATTR_STATE		0U
#define MV7080_NWA_ATTR_OPER_STATE	1U
#define MV7080_NWA_ATTR_MTU		2U
#define MV7080_NWA_ATTR_STATS		14U
#define MV7080_NWA_CNT_MAX		32U
#define MV7080_NWA_ATTR_PROMISC		69U
#define MV7080_NWA_ATTR_FEATURES	71U
#define MV7080_PPORT_HW_F_MASK		3U	/* bit0 RXCSUM, bit1 CSUM */
#define MV7080_NWA_ATTR_ALLMULTI	70U
#define MV7080_NWA_ATTR_MC_ADD		73U
#define MV7080_NWA_ATTR_MC_DELETE	74U
#define MV7080_NWA_ATTR_UC_ADD		76U
#define MV7080_NWA_ATTR_UC_DELETE	77U
#define MV7080_NWA_ATTR_MAC		3U
#define MV7080_NWA_ATTR_SPEED		4U
#define MV7080_NWA_ATTR_TYPE		10U
#define MV7080_NWA_ATTR_FEC		11U
#define MV7080_NWA_ATTR_SUPP_LINK_MODES	64U
#define MV7080_NWA_ATTR_ADV		67U
#define MV7080_NWA_ATTR_LP_ADV		68U
#define MV7080_NWA_ATTR_PAUSE		72U
#define MV7080_NWA_ATTR_MDIX		79U
#define MV7080_NWA_ATTR_PHY_ID		80U
#define MV7080_NWA_ATTR_MODULE_INFO	82U
#define MV7080_NWA_ATTR_MODULE_EEPROM	83U
#define MV7080_NWA_ATTR_KSETTINGS	85U
#define MV7080_NWA_MAX_PORTS		100U
#define MV7080_NWA_PORT_SZ		20U
#define MV7080_NWA_REPLY_MAX		2048U
#define MV7080_NWA_LOG_PORTS		16U

static bool nwa_cmd_test;
module_param(nwa_cmd_test, bool, 0444);
MODULE_PARM_DESC(nwa_cmd_test, "send NWA SWITCH_INIT + PORT_ATTR_GET once nwa is ready (needs mgmt_cmd_test=1)");

static bool nwa_port_up;
module_param(nwa_port_up, bool, 0444);
MODULE_PARM_DESC(nwa_port_up, "with nwa_cmd_test: also PORT_ATTR_SET STATE=up on each port");

/* One request/reply on the nwa command mailbox; returns reply length or -errno. */
static int mv7080_nwa_cmd_locked(struct mv7080_dev *mv, const u8 *in, u32 in_len,
				 u8 *out, u32 out_max)
{
	void __iomem *w = mv->bar0 + MV7080_NWA_WIN_OFFSET;
	u32 cmd_offs = ioread32(w + MV7080_NWA_REG_CMD_OFFS);
	u32 cmd_len = ioread32(w + MV7080_NWA_REG_CMD_LEN);
	unsigned long end = jiffies + 3 * HZ;
	u32 rlen, i;

	if (cmd_offs != MV7080_NWA_READY_LEN || in_len % 4 || in_len > cmd_len)
		return -EINVAL;
	while (ioread32(w + MV7080_NWA_REG_RCV_CTL)) {
		if (time_after(jiffies, end))
			return -EBUSY;
		msleep(1);
	}
	for (i = 0; i < in_len; i += 4)
		iowrite32(get_unaligned_le32(in + i), w + cmd_offs + i);
	iowrite32(in_len, w + MV7080_NWA_REG_REQ_LEN);
	wmb();
	iowrite32(MV7080_NWA_F_REQ_SENT, w + MV7080_NWA_REG_REQ_CTL);

	end = jiffies + 5 * HZ;
	while (ioread32(w + MV7080_NWA_REG_RCV_CTL) != MV7080_NWA_F_REPL_SENT) {
		if (time_after(jiffies, end))
			return -ETIMEDOUT;
		msleep(1);
	}
	rlen = ioread32(w + MV7080_NWA_REG_RCV_LEN);
	if (rlen > out_max || cmd_offs + in_len + rlen > MV7080_NWA_WIN_SIZE) {
		iowrite32(MV7080_NWA_F_REPL_RCVD, w + MV7080_NWA_REG_REQ_CTL);
		return -EMSGSIZE;
	}
	for (i = 0; i < ALIGN(rlen, 4) && i + 4 <= out_max; i += 4)
		put_unaligned_le32(ioread32(w + cmd_offs + in_len + i), out + i);
	iowrite32(MV7080_NWA_F_REPL_RCVD, w + MV7080_NWA_REG_REQ_CTL);
	return rlen;
}

static int mv7080_nwa_cmd(struct mv7080_dev *mv, const u8 *in, u32 in_len,
			  u8 *out, u32 out_max)
{
	int r;

	mutex_lock(&mv->nwa_lock);
	r = mv7080_nwa_cmd_locked(mv, in, in_len, out, out_max);
	mutex_unlock(&mv->nwa_lock);
	return r;
}

static bool nwa_debug;
module_param(nwa_debug, bool, 0644);
MODULE_PARM_DESC(nwa_debug, "log every NWA PORT_ATTR get/set (attr, port tag, param length, reply length, status); runtime-writable in /sys/module/mv7080_probe/parameters");

static int mv7080_nwa_port_attr_buf(struct mv7080_dev *mv, bool set, u32 attr,
				    u32 port, const void *param, u32 plen, u8 *rep)
{
	u8 req[32] = {};
	int r;

	put_unaligned_le32(set ? MV7080_NWA_MSG_PORT_ATTR_SET :
			   MV7080_NWA_MSG_PORT_ATTR_GET, req + 0);
	put_unaligned_le32(attr, req + 4);
	put_unaligned_le32(port, req + 8);
	if (param && plen <= 16)
		memcpy(req + 16, param, plen);
	r = mv7080_nwa_cmd(mv, req, sizeof(req), rep, MV7080_NWA_REPLY_MAX);
	if (nwa_debug)
		dev_info(&mv->pdev->dev, "nwa: %s attr=%u tag=0x%x plen=%u -> r=%d status=%u data=%*phN\n",
			 set ? "SET" : "GET", attr, port, plen, r,
			 r >= 8 ? get_unaligned_le32(rep + 4) : 0xffff,
			 r >= 16 ? 8 : 0, rep + 8);
	return r;
}

static int mv7080_nwa_port_attr(struct mv7080_dev *mv, bool set, u32 attr,
				u32 port, u8 val, u8 *rep)
{
	return mv7080_nwa_port_attr_buf(mv, set, attr, port, &val, 1, rep);
}

static bool nwa_netdev;
module_param(nwa_netdev, bool, 0444);
MODULE_PARM_DESC(nwa_netdev, "with nwa_cmd_test: register one netdev (mvpN) per port with its MAC/MTU; xmit drops for now");

static bool nwa_features;
module_param(nwa_features, bool, 0444);
MODULE_PARM_DESC(nwa_features, "with nwa_netdev: at mvpN registration send PORT_ATTR_SET FEATURES (valid|config bits from SWITCH_INIT)");

/* Per-port NPU filter state: promisc, allmulti and the uc/mc shadow lists. */
#define MV7080_PORT_FILT_MAX	32
/* Port flags: only a MNG, non-LAG port gets the full (ext) hw ops;
 * int and lag ports are read-only. */
#define MV7080_NWA_MNG_PORT_FLAG	BIT(0)
#define MV7080_NWA_LAG_PORT_FLAG	BIT(1)
#define MV7080_NWA_PORT_IS_EXT(f) \
	(((f) & (MV7080_NWA_MNG_PORT_FLAG | MV7080_NWA_LAG_PORT_FLAG)) == MV7080_NWA_MNG_PORT_FLAG)

struct mv7080_port {
	struct mv7080_dev *mv;
	struct net_device *ndev;
	u32 tag;
	u32 flags;		/* SWITCH_INIT port flags */
	u8 lif;			/* fastpath iface id = SWITCH_INIT port index */
	bool lif_added;		/* the NPU holds a valid LIF: later changes are updates */
	bool lif_l2;		/* bridge port: usfp programs the LIF in L2 mode */
	u32 msg_level;
	struct work_struct rx_work;
	struct mutex rx_lock;
	bool hw_promisc;
	bool hw_allmulti;
	unsigned int n_uc, n_mc;
	u8 uc[MV7080_PORT_FILT_MAX][ETH_ALEN];
	u8 mc[MV7080_PORT_FILT_MAX][ETH_ALEN];
};

/* CC_PF_ADD_VLAN: tells the NPU's classifier to forward this port's tag
 * into the PF's GIU ingress queues. */
static int mv7080_port_set_state(struct net_device *ndev, u8 up)
{
	struct mv7080_port *p = netdev_priv(ndev);
	u8 *rep = kzalloc(MV7080_NWA_REPLY_MAX, GFP_KERNEL);
	int r;

	if (!rep)
		return -ENOMEM;
	if (!MV7080_NWA_PORT_IS_EXT(p->flags)) {
		kfree(rep);
		return 0;
	}
	r = mv7080_nwa_port_attr(p->mv, true, MV7080_NWA_ATTR_STATE, p->tag, up, rep);
	if (r >= 8 && get_unaligned_le32(rep + 4))
		r = -EIO;
	kfree(rep);
	return r < 0 ? r : 0;
}

/* Port open order: MTU, MAC, STATE, then PROMISC (ALLMULTI only if IFF_ALLMULTI) */
/* Rx mode for the PF: with no PF netdev, its inputs come from the open mvpN ports
 * (each port's MAC is added to the PF; mc/allmulti state propagates the same way). */
#define MV7080_PF_UC_PROMISC	BIT(5)	/* AGNIC_FLAG_UC_PROMISC */
#define MV7080_PF_MC_PROMISC	BIT(6)	/* AGNIC_FLAG_MC_PROMISC */
#define MV7080_PF_MC_FILT_MAX	10	/* AGNIC_MAC_MC_FILT_MAX */

static void mv7080_pf_mc_cmd(struct mv7080_dev *mv, u8 code, const u8 *mac)
{
	u8 resp[MV7080_MGMT_RESP_LEN];

	/* no-wait, as agnic_add_mac_addr(); REMOVE uses the same 6-byte layout */
	if (mv7080_mgmt_cmd(mv, code, mac, ETH_ALEN, true, resp))
		dev_err(&mv->pdev->dev, "mgmt: multicast address %s failed\n",
			code == MV7080_CC_PF_MC_ADD_ADDR ? "add" : "remove");
}

static void mv7080_pf_set_rx_mode(struct mv7080_dev *mv)
{
	u8 want[MV7080_PF_MC_FILT_MAX + 1][ETH_ALEN];
	unsigned int uc = 0, nw = 0, i, j;
	bool promisc = rx_promisc, allmulti = rx_promisc;
	u8 req[1], resp[MV7080_MGMT_RESP_LEN];

	mutex_lock(&mv->pf_rx_lock);
	if (!mv->pf_rx_ready)
		goto out;

	for (i = 0; i < mv->nports; i++) {
		struct net_device *nd = mv->port_ndev[i];
		struct netdev_hw_addr *ha;

		if (!netif_running(nd))
			continue;
		uc++;
		promisc |= !!(nd->flags & IFF_PROMISC);
		allmulti |= !!(nd->flags & IFF_ALLMULTI);
		netif_addr_lock_bh(nd);
		netdev_for_each_mc_addr(ha, nd) {
			for (j = 0; j < nw; j++)
				if (ether_addr_equal(want[j], ha->addr))
					break;
			if (j == nw && nw < ARRAY_SIZE(want))
				ether_addr_copy(want[nw++], ha->addr);
		}
		netif_addr_unlock_bh(nd);
	}

	if ((promisc || uc > 0) && !(mv->pf_rx_flags & MV7080_PF_UC_PROMISC)) {
		req[0] = 1;
		mv7080_dq_cmd(mv, "CC_PF_PROMISC", MV7080_CC_PF_PROMISC, req, 1, resp);
		mv->pf_rx_flags |= MV7080_PF_UC_PROMISC;
	} else if (!promisc && !uc && (mv->pf_rx_flags & MV7080_PF_UC_PROMISC)) {
		req[0] = 0;
		mv7080_dq_cmd(mv, "CC_PF_PROMISC", MV7080_CC_PF_PROMISC, req, 1, resp);
		mv->pf_rx_flags &= ~MV7080_PF_UC_PROMISC;
	}

	if ((allmulti || nw > MV7080_PF_MC_FILT_MAX) &&
	    !(mv->pf_rx_flags & MV7080_PF_MC_PROMISC)) {
		req[0] = 1;
		mv7080_dq_cmd(mv, "CC_PF_MC_PROMISC", MV7080_CC_PF_MC_PROMISC, req, 1, resp);
		mv->pf_rx_flags |= MV7080_PF_MC_PROMISC;
		mv->pf_mc_cnt = 0;	/* hw flushes its list on entering mc promisc */
	} else if (!allmulti && nw <= MV7080_PF_MC_FILT_MAX &&
		   (mv->pf_rx_flags & MV7080_PF_MC_PROMISC)) {
		req[0] = 0;
		mv7080_dq_cmd(mv, "CC_PF_MC_PROMISC", MV7080_CC_PF_MC_PROMISC, req, 1, resp);
		mv->pf_rx_flags &= ~MV7080_PF_MC_PROMISC;
	}

	if (mv->pf_rx_flags & MV7080_PF_MC_PROMISC)
		goto out;

	/* remove addresses no longer wanted, then add new ones */
	for (i = 0; i < mv->pf_mc_cnt;) {
		for (j = 0; j < nw; j++)
			if (ether_addr_equal(mv->pf_mc[i], want[j]))
				break;
		if (j < nw) {
			i++;
			continue;
		}
		mv7080_pf_mc_cmd(mv, MV7080_CC_PF_MC_REMOVE_ADDR, mv->pf_mc[i]);
		ether_addr_copy(mv->pf_mc[i], mv->pf_mc[--mv->pf_mc_cnt]);
	}
	for (j = 0; j < nw && mv->pf_mc_cnt < MV7080_PF_MC_FILT_MAX; j++) {
		for (i = 0; i < mv->pf_mc_cnt; i++)
			if (ether_addr_equal(mv->pf_mc[i], want[j]))
				break;
		if (i < mv->pf_mc_cnt)
			continue;
		mv7080_pf_mc_cmd(mv, MV7080_CC_PF_MC_ADD_ADDR, want[j]);
		ether_addr_copy(mv->pf_mc[mv->pf_mc_cnt++], want[j]);
	}
out:
	mutex_unlock(&mv->pf_rx_lock);
}

static void mv7080_pf_rx_work(struct work_struct *work)
{
	mv7080_pf_set_rx_mode(container_of(work, struct mv7080_dev, pf_rx_work));
}

static u32 mv7080_port_hw_attr(struct net_device *ndev, u32 attr, const void *par,
			       u32 len, u32 *st)
{
	struct mv7080_port *p = netdev_priv(ndev);
	u8 *rep = kzalloc(MV7080_NWA_REPLY_MAX, GFP_KERNEL);
	int r;

	*st = 0xffff;
	if (!rep)
		return *st;
	if (!MV7080_NWA_PORT_IS_EXT(p->flags)) {
		kfree(rep);
		*st = 0;
		return 0;
	}
	r = mv7080_nwa_port_attr_buf(p->mv, true, attr, p->tag, par, len, rep);
	*st = r >= 8 ? get_unaligned_le32(rep + 4) : 0xffff;
	kfree(rep);
	return *st;
}

/* pport_dev_{uc,mc}_filter_add/delete(): reconcile the NPU filter list (kept
 * in shadow[]) with the netdev's current list (want[]).
 */
static void mv7080_port_filt_sync(struct net_device *ndev, u32 add, u32 del,
				  u8 (*shadow)[ETH_ALEN], unsigned int *n_sh,
				  u8 (*want)[ETH_ALEN], unsigned int n_want)
{
	u8 keep[MV7080_PORT_FILT_MAX][ETH_ALEN];
	unsigned int i, j, n = 0;
	u32 st;

	for (i = 0; i < *n_sh; i++) {
		for (j = 0; j < n_want; j++)
			if (ether_addr_equal(shadow[i], want[j]))
				break;
		if (j < n_want) {
			ether_addr_copy(keep[n++], shadow[i]);
			continue;
		}
		if (mv7080_port_hw_attr(ndev, del, shadow[i], ETH_ALEN, &st))
			netdev_err(ndev, "nwa: filter delete attr=%u %pM status=%u\n",
				   del, shadow[i], st);
	}
	for (j = 0; j < n_want; j++) {
		for (i = 0; i < n; i++)
			if (ether_addr_equal(keep[i], want[j]))
				break;
		if (i < n)
			continue;
		if (mv7080_port_hw_attr(ndev, add, want[j], ETH_ALEN, &st))
			netdev_err(ndev, "nwa: filter add attr=%u %pM status=%u\n",
				   add, want[j], st);
		else
			ether_addr_copy(keep[n++], want[j]);
	}
	for (i = 0; i < n; i++)
		ether_addr_copy(shadow[i], keep[i]);
	*n_sh = n;
}

/* pport_promisc_set() + pport_allmulti_set() + pport_sync_rx_mode(): push the
 * port's rx mode and UC/MC lists to the NPU. Process context only.
 * rx_promisc forces promisc as a test aid on top of the netdev flag.
 */
static void mv7080_port_rx_sync(struct net_device *ndev)
{
	struct mv7080_port *p = netdev_priv(ndev);
	u8 uc[MV7080_PORT_FILT_MAX][ETH_ALEN], mc[MV7080_PORT_FILT_MAX][ETH_ALEN];
	unsigned int n_uc = 0, n_mc = 0;
	bool promisc, allmulti;
	struct netdev_hw_addr *ha;
	u8 v;
	u32 st;

	mutex_lock(&p->rx_lock);
	if (!netif_running(ndev))
		goto out;

	netif_addr_lock_bh(ndev);
	promisc = rx_promisc || (ndev->flags & IFF_PROMISC);
	allmulti = ndev->flags & IFF_ALLMULTI;
	netdev_for_each_uc_addr(ha, ndev)
		if (n_uc < MV7080_PORT_FILT_MAX)
			ether_addr_copy(uc[n_uc++], ha->addr);
	netdev_for_each_mc_addr(ha, ndev)
		if (n_mc < MV7080_PORT_FILT_MAX)
			ether_addr_copy(mc[n_mc++], ha->addr);
	netif_addr_unlock_bh(ndev);

	if (p->hw_promisc != promisc) {
		v = promisc;
		if (!mv7080_port_hw_attr(ndev, MV7080_NWA_ATTR_PROMISC, &v, 1, &st))
			p->hw_promisc = promisc;
	}
	/* no HW allmulti needed while the netdev itself is promisc */
	if (!(ndev->flags & IFF_PROMISC) && p->hw_allmulti != allmulti) {
		v = allmulti;
		if (!mv7080_port_hw_attr(ndev, MV7080_NWA_ATTR_ALLMULTI, &v, 1, &st))
			p->hw_allmulti = allmulti;
	}
	mv7080_port_filt_sync(ndev, MV7080_NWA_ATTR_UC_ADD, MV7080_NWA_ATTR_UC_DELETE,
			      p->uc, &p->n_uc, uc, n_uc);
	mv7080_port_filt_sync(ndev, MV7080_NWA_ATTR_MC_ADD, MV7080_NWA_ATTR_MC_DELETE,
			      p->mc, &p->n_mc, mc, n_mc);
out:
	mutex_unlock(&p->rx_lock);
}

static void mv7080_port_rx_work(struct work_struct *work)
{
	struct mv7080_port *p = container_of(work, struct mv7080_port, rx_work);

	mv7080_port_rx_sync(p->ndev);
}

/* pport_dev_open(): MTU, MAC, STATE up, then promisc/allmulti/filters */
/* RPC facility, host side: state block and 16 B command descriptors in the rpc window,
 * payloads in host DMA buffers, one h2t doorbell. Used for LIF and pport-tag updates. */
#define MV7080_RPC_STATE_MAGIC		0xD7D3AB00U
#define MV7080_RPC_STATE_SIZE		232U
#define MV7080_RPC_STATE_SIZE_Q		(MV7080_RPC_STATE_SIZE / 8)
#define MV7080_RPC_RING_LO_OFFSET	72U	/* offsetof(struct rpc_state, ring_lo) */
#define MV7080_RPC_RING_SIZE		32U
#define MV7080_RPC_DESC_PER_RING	256U
#define MV7080_RPC_BAR_DESC_SIZE	16U
#define MV7080_RPC_DATA_MAX		4096U
#define MV7080_RPC_USERDATA_MAX		(MV7080_RPC_DATA_MAX - 32U)
#define MV7080_RPC_AGG_BUF_SIZE		(MV7080_RPC_DESC_PER_RING * MV7080_RPC_DATA_MAX / 2)
#define MV7080_RPC_BUF_DESC_SIZE	8U
#define MV7080_RPC_DESC_NO_AGG_DMA	2U
#define MV7080_RPC_RC_ERRNO_BIT		BIT(15)
#define MV7080_RPC_HI_RING_OFFSET	(MV7080_RPC_RING_LO_OFFSET + MV7080_RPC_RING_SIZE)
#define MV7080_RPC_HI_DESC_OFFSET	\
	(MV7080_RPC_STATE_SIZE + MV7080_RPC_DESC_PER_RING * MV7080_RPC_BAR_DESC_SIZE)
/* enum rpc_cmd_type */
#define MV7080_RPC_CMD_FW_STATE_REV_SET		0
#define MV7080_RPC_CMD_FW_L3_FWD_STATE_REV_SET	1
#define MV7080_RPC_CMD_FW_CFG_PARAMS_SET	2
#define MV7080_RPC_CMD_LIF_ADD_UPDATE	3
#define MV7080_RPC_CMD_PPORT_UPDATE	5
#define MV7080_RPC_CMD_NHOP_PROGRAM	6
#define MV7080_RPC_CMD_MFLOW_PROGRAM	8
#define MV7080_RPC_CMD_FLOW_CREATE_FP	10
#define MV7080_RPC_CMD_CONN_RECLAIM_FP	16
#define MV7080_RPC_CMD_ADD_LIVE_UID	18
#define MV7080_RPC_CMD_PLATFORM_READ	36
/* ctrl_map: cookie, handshake, h2t_dbell_cnt, then {u64 address, u32 data} per h2t dbell */
#define MV7080_CTRL_H2T_DBELL_CNT	8U
#define MV7080_CTRL_H2T_DBELL_MSG	16U
#define MV7080_HS_TRGT_H2T_DBELL	BIT(2)
/* fastpath_defs.h */
#define MV7080_LIF_FWD_MODE_L2		1U
#define MV7080_LIF_FWD_MODE_L3		2U
#define MV7080_LIF_M_MAC		0x0001U
#define MV7080_LIF_M_MTU		0x0002U
#define MV7080_LIF_M_FWD		0x0004U
#define MV7080_LIF_M_ADMIN_DISABLED	0x0008U
#define MV7080_LIF_M_UPDATE	\
	(MV7080_LIF_M_MAC | MV7080_LIF_M_MTU | MV7080_LIF_M_FWD | MV7080_LIF_M_ADMIN_DISABLED)
#define MV7080_SP2FP_RC_INVALID_PARAMETER	1
#define MV7080_FP_FW_CFG_OFFLOAD	0x001U
#define MV7080_NHOP_FLAG_L3		0x01U
#define MV7080_FP_CONN_VERDICT_CUT_THRU	2U
#define MV7080_FP_CONN_VALID		1U
#define MV7080_FP_MF_ACTIVE		2U
#define MV7080_FP_MF_ACT_FWD		1U
#define MV7080_FP_MFLOW_IDENT_MASK	0x7fffffffU	/* id + rev, without the valid bit */
/* usfp metadata.h: struct usfp_kn_md (NPU -> host) */
#define MV7080_META_FP2SP_MAGIC		0xB44399A2U
#define MV7080_META_FP2SP_FLOW_VALID	BIT(0)
#define MV7080_LIF_MTU_MIN		68U
#define MV7080_LIF_MTU_MAX		9000U

static bool tx_md_valid = true;
module_param(tx_md_valid, bool, 0444);
MODULE_PARM_DESC(tx_md_valid, "set md_valid = 1 in the 64-byte tx metadata after the port tag; 0 = all-zero metadata (builds up to b37)");

static bool rpc_lif = true;
module_param(rpc_lif, bool, 0444);
MODULE_PARM_DESC(rpc_lif, "at mvpN open/stop program the NPU fastpath over the rpc facility: LIF add/update (mac, mtu, admin state, L3) and pport tag <-> iface id");

/* mv_send_dbell(): the rpc facility's h2t dbell is the first entry of the
 * ctrl map table (ctrl, mvmgmt and nwa have none); write its data word to
 * the target register BAR at the address the NPU published.
 */
static int mv7080_rpc_dbell(struct mv7080_dev *mv)
{
	void __iomem *msg = mv->ctrl_win + MV7080_CTRL_H2T_DBELL_MSG;
	u64 addr;
	u32 data;

	if (!(ioread32(mv->ctrl_win + 4) & MV7080_HS_TRGT_H2T_DBELL) ||
	    !ioread32(mv->ctrl_win + MV7080_CTRL_H2T_DBELL_CNT))
		return -EAGAIN;
	addr = readq(msg);
	data = ioread32(msg + 8);
	if (!addr || addr + 4 > pci_resource_len(mv->pdev, MV7080_BAR_DBG))
		return -EAGAIN;
	iowrite32(data, mv->bar4 + addr);
	return 0;
}

static int mv7080_rpc_wait_ack(void __iomem *win, u64 cfg)
{
	int i;

	for (i = 0; i < 200; i++) {
		msleep(20);
		if (readq(win) != cfg)
			return 0;
	}
	return -ETIMEDOUT;
}

static void mv7080_rpc_free(struct mv7080_dev *mv)
{
	int i;

	for (i = 0; i < 2; i++) {
		if (mv->rpc_buf[i])
			dma_free_coherent(&mv->pdev->dev, MV7080_RPC_AGG_BUF_SIZE,
					  mv->rpc_buf[i], mv->rpc_buf_dma[i]);
		mv->rpc_buf[i] = NULL;
	}
}

/* rpc_provider_init() + rpc_init_config(1): one low and one high priority ring */
static int mv7080_rpc_init(struct mv7080_dev *mv)
{
	struct device *dev = &mv->pdev->dev;
	void __iomem *win = mv->ctrl_win + MV7080_RPC_WIN_OFFSET;
	u64 q[MV7080_RPC_STATE_SIZE_Q] = {};
	u64 start = U64_MAX - 2 * MV7080_RPC_DESC_PER_RING;
	int i, r;

	dev_info(dev, "rpc: h2t dbell cnt=%u addr=0x%llx data=0x%x handshake=0x%x\n",
		 ioread32(mv->ctrl_win + MV7080_CTRL_H2T_DBELL_CNT),
		 readq(mv->ctrl_win + MV7080_CTRL_H2T_DBELL_MSG),
		 ioread32(mv->ctrl_win + MV7080_CTRL_H2T_DBELL_MSG + 8),
		 ioread32(mv->ctrl_win + 4));
	writeq(0, win);
	wmb();
	r = mv7080_rpc_dbell(mv);
	if (r) {
		dev_err(dev, "rpc: h2t doorbell not available (%d)\n", r);
		return r;
	}
	r = mv7080_rpc_wait_ack(win, 0);
	if (r) {
		dev_err(dev, "rpc: NPU RPC reset not acknowledged\n");
		return r;
	}
	dev_info(dev, "rpc: Allocating 2 aggregate buffers of %u size\n", MV7080_RPC_AGG_BUF_SIZE);
	for (i = 0; i < 2; i++) {
		mv->rpc_buf[i] = dma_alloc_coherent(dev, MV7080_RPC_AGG_BUF_SIZE,
						    &mv->rpc_buf_dma[i], GFP_KERNEL);
		if (!mv->rpc_buf[i]) {
			mv7080_rpc_free(mv);
			return -ENOMEM;
		}
	}
	/* cfg: magic, revision, active_hi_rings = 1, reconfig_done = 0 */
	q[0] = MV7080_RPC_STATE_MAGIC | ((u64)((jiffies % U16_MAX) & 0xffff) << 32) | (1ULL << 48);
	/* ring_lo: ring 0, dbell 0 */
	q[9] = start;
	q[10] = start;
	q[11] = MV7080_RPC_RING_LO_OFFSET | ((u64)MV7080_RPC_STATE_SIZE << 32);
	q[12] = MV7080_RPC_DESC_PER_RING;
	/* rings[0]: ring_num 1, f_index 0, dbell 0, shared 1 (single dbell) */
	q[13] = start;
	q[14] = start;
	q[15] = MV7080_RPC_HI_RING_OFFSET | ((u64)MV7080_RPC_HI_DESC_OFFSET << 32);
	q[16] = MV7080_RPC_DESC_PER_RING | (1ULL << 32) | (1ULL << 56);
	for (i = 0; i < MV7080_RPC_STATE_SIZE_Q; i++)
		writeq(q[i], win + 8 * i);
	wmb();
	r = mv7080_rpc_dbell(mv);
	if (!r)
		r = mv7080_rpc_wait_ack(win, q[0]);
	if (r) {
		dev_err(dev, "rpc: NPU RPC reconfiguration not acknowledged (%llx) ret=%d\n", q[0], r);
		writeq(0, win);
		mv7080_rpc_dbell(mv);
		msleep(100);
		mv7080_rpc_free(mv);
		return r;
	}
	msleep(100);
	mv->rpc_posted = start;
	mv->rpc_ready = true;
	dev_info(dev, "rpc: configured, 1 high priority ring, cfg %llx -> %llx\n", q[0], readq(win));
	return 0;
}

static void mv7080_rpc_clean(struct mv7080_dev *mv)
{
	void __iomem *win = mv->ctrl_win + MV7080_RPC_WIN_OFFSET;

	mutex_lock(&mv->rpc_lock);
	if (mv->rpc_ready) {
		mv->rpc_ready = false;
		writeq(0, win);
		wmb();
		if (!mv7080_rpc_dbell(mv))
			mv7080_rpc_wait_ack(win, 0);
	}
	mv7080_rpc_free(mv);
	mutex_unlock(&mv->rpc_lock);
}

/* rpc_communicate() on high priority ring 0, one command at a time; the
 * payload always sits at the start of the buffer (NO_AGG_DMA, as the first
 * command of an empty aggregate buffer). Returns the handler rc (>= 0) or
 * a negative errno.
 */
static int mv7080_rpc_xfer(struct mv7080_dev *mv, u8 cmd, const void *in, u32 in_sz,
			   void *out, u32 out_sz, u32 *out_len)
{
	void __iomem *win = mv->ctrl_win + MV7080_RPC_WIN_OFFSET;
	void __iomem *desc;
	u8 *buf;
	u64 posted;
	int r, i;

	if (in_sz > MV7080_RPC_USERDATA_MAX || out_sz > MV7080_RPC_USERDATA_MAX)
		return -EINVAL;
	mutex_lock(&mv->rpc_lock);
	if (!mv->rpc_ready) {
		r = mv->rpc_failed ? -ENODEV : mv7080_rpc_init(mv);
		if (r) {
			mv->rpc_failed = true;
			goto out;
		}
	}
	buf = mv->rpc_buf[1];
	/* rpc_send_sync(): the response area past the request is cleared too, so a
	 * stale done-magic cannot match
	 */
	memset(buf, 0, MV7080_RPC_BUF_DESC_SIZE + roundup(max(in_sz, out_sz), 8) + 8);
	put_unaligned_le16(out_sz, buf);	/* rpc_cmd_buf_desc: resp_buff_sz, reserved, cmd */
	buf[3] = cmd;
	if (in_sz)
		memcpy(buf + MV7080_RPC_BUF_DESC_SIZE, in, in_sz);
	desc = win + MV7080_RPC_HI_DESC_OFFSET +
	       MV7080_RPC_BAR_DESC_SIZE * (mv->rpc_posted & (MV7080_RPC_DESC_PER_RING - 1));
	writeq(mv->rpc_buf_dma[1], desc);
	writeq(in_sz | ((u64)MV7080_RPC_DESC_NO_AGG_DMA << 16), desc + 8);
	wmb();
	posted = ++mv->rpc_posted;
	writeq(posted, win + MV7080_RPC_HI_RING_OFFSET);
	r = mv7080_rpc_dbell(mv);
	if (r)
		goto out;
	r = -ETIMEDOUT;
	for (i = 0; i < 2000; i++) {
		/* rpc_resp_buf_desc: rc, descriptor_done, unused, magic_seed, payload_len */
		if (READ_ONCE(buf[2])) {
			u32 plen = get_unaligned_le16(buf + 6);
			u32 exp = (u32)(get_unaligned_le64(buf) + posted);

			if (plen <= MV7080_RPC_USERDATA_MAX &&
			    get_unaligned_le32(buf + MV7080_RPC_BUF_DESC_SIZE + roundup(plen, 4)) == exp) {
				u16 rc = get_unaligned_le16(buf);

				r = (rc & MV7080_RPC_RC_ERRNO_BIT) ?
					-(int)(rc & ~MV7080_RPC_RC_ERRNO_BIT) : rc;
				if (out && plen) {
					plen = min(plen, out_sz);
					memcpy(out, buf + MV7080_RPC_BUF_DESC_SIZE, plen);
					if (out_len)
						*out_len = plen;
				}
				break;
			}
		}
		usleep_range(50, 100);
	}
out:
	mutex_unlock(&mv->rpc_lock);
	return r;
}

static int mv7080_rpc_cmd(struct mv7080_dev *mv, u8 cmd, const void *in, u32 in_sz)
{
	return mv7080_rpc_xfer(mv, cmd, in, in_sz, NULL, 0, NULL);
}

/* Fastpath enable (firewall acceleration): platform read, state revisions, then the fw
 * cfg word; FP_FW_CFG_OFFLOAD lets the NPU forward microflows itself. */
static int fp_enable;
static unsigned int fp_cfg = 0x27;
module_param(fp_cfg, uint, 0444);
MODULE_PARM_DESC(fp_cfg, "fastpath fw cfg word sent when fp_enable=1 (FP_FW_CFG_*: 0x01 offload, 0x02 tcp seq check, 0x04 ips, 0x08 fintrack, 0x20 inj recovery); default 0x27 (0x2f without fintrack): FIN/RST come to the host, which then reclaims the connection");
static struct mv7080_dev *mv7080_fp_mv;	/* rtnl */

static void mv7080_port_lif(struct net_device *ndev, bool up);

static unsigned int fp_max_flows = 4;
module_param(fp_max_flows, uint, 0644);
MODULE_PARM_DESC(fp_max_flows, "connections the driver hands to the NPU fastpath at one time (0 = none, max 16); IPv4 TCP/UDP forwarded between mvpN ports");
static unsigned int fp_bridge_ctl = 0xe;
module_param(fp_bridge_ctl, uint, 0644);
MODULE_PARM_DESC(fp_bridge_ctl, "microflow bridge_control bits: 1 overwrite vlan, 2 overwrite dst mac, 4 overwrite src mac, 8 update ttl; default 0xe (routed)");
static unsigned int fp_mflow_to;
module_param(fp_mflow_to, uint, 0644);
MODULE_PARM_DESC(fp_mflow_to, "microflow timeout in seconds sent with each microflow; 0 = the platform default from PLATFORM_READ");
static bool fp_tx_echo = true;
module_param(fp_tx_echo, bool, 0644);
MODULE_PARM_DESC(fp_tx_echo, "copy the microflow id of a forwarded packet into its tx metadata");

static u32 mv7080_fp_learn_hash(__be32 saddr, __be32 daddr, __be16 sport, __be16 dport, u8 proto)
{
	return jhash_3words((__force u32)saddr, (__force u32)daddr,
			    ((u32)(__force u16)sport << 16) | (__force u16)dport, proto) &
	       (MV7080_FP_LEARN_SZ - 1);
}

/* rx: remember which microflow id the NPU gave this IPv4 TCP/UDP tuple */
static void mv7080_fp_learn_rx(struct mv7080_dev *mv, const u8 *eth, u32 len, u32 ident)
{
	const struct iphdr *iph = (const struct iphdr *)(eth + ETH_HLEN);
	struct mv7080_fp_learn *e;
	const u8 *l4;
	__be16 sport, dport;
	unsigned long flags;

	if (len < ETH_HLEN + sizeof(*iph) + 4 ||
	    get_unaligned_be16(eth + 12) != ETH_P_IP ||
	    iph->version != 4 || iph->ihl < 5 ||
	    (iph->frag_off & htons(0x3fff)) ||
	    (iph->protocol != IPPROTO_TCP && iph->protocol != IPPROTO_UDP) ||
	    len < ETH_HLEN + iph->ihl * 4U + 4)
		return;
	l4 = (const u8 *)iph + iph->ihl * 4U;
	memcpy(&sport, l4, 2);
	memcpy(&dport, l4 + 2, 2);
	e = &mv->fp_learn[mv7080_fp_learn_hash(iph->saddr, iph->daddr, sport, dport, iph->protocol)];
	if (e->ident == ident && e->saddr == iph->saddr && e->daddr == iph->daddr &&
	    e->sport == sport && e->dport == dport && e->proto == iph->protocol)
		return;
	spin_lock_irqsave(&mv->fp_lock, flags);
	e->saddr = iph->saddr;
	e->daddr = iph->daddr;
	e->sport = sport;
	e->dport = dport;
	e->proto = iph->protocol;
	e->ident = ident;
	spin_unlock_irqrestore(&mv->fp_lock, flags);
}

/* tx of a forwarded packet: returns the microflow id it was received with (0 =
 * unknown) and, once conntrack has the connection established, queues the
 * connection / this direction for programming. FIN and RST end the offload.
 */
static u32 mv7080_fp_tx(struct mv7080_port *p, struct sk_buff *skb)
{
	struct mv7080_dev *mv = p->mv;
	const struct nf_conntrack_tuple *t;
	enum ip_conntrack_info ctinfo;
	struct mv7080_fp_slot *s = NULL, *free = NULL;
	struct mv7080_fp_learn *e;
	struct mv7080_fp_dir *d;
	const struct iphdr *iph;
	const u8 *eth = skb->data;
	struct nf_conn *ct;
	unsigned int dir, i, used = 0;
	unsigned long flags;
	bool end = false, kick = false;
	u32 ident = 0;
	u8 proto;

	if (skb->sk || skb->protocol != htons(ETH_P_IP) ||
	    skb_headlen(skb) < ETH_HLEN + sizeof(*iph))
		return 0;
	ct = nf_ct_get(skb, &ctinfo);
	if (!ct)
		return 0;
	dir = CTINFO2DIR(ctinfo);
	t = &ct->tuplehash[dir].tuple;
	proto = t->dst.protonum;
	if (t->src.l3num != AF_INET || (proto != IPPROTO_TCP && proto != IPPROTO_UDP))
		return 0;
	iph = (const struct iphdr *)(eth + ETH_HLEN);
	if (proto == IPPROTO_TCP) {
		if (iph->ihl < 5 || skb_headlen(skb) < ETH_HLEN + iph->ihl * 4U + 14)
			return 0;
		end = ((const u8 *)iph)[iph->ihl * 4U + 13] & 0x07;	/* FIN, SYN, RST */
	}
	spin_lock_irqsave(&mv->fp_lock, flags);
	e = &mv->fp_learn[mv7080_fp_learn_hash(t->src.u3.ip, t->dst.u3.ip, t->src.u.all,
					       t->dst.u.all, proto)];
	if (e->ident && e->saddr == t->src.u3.ip && e->daddr == t->dst.u3.ip &&
	    e->sport == t->src.u.all && e->dport == t->dst.u.all && e->proto == proto)
		ident = e->ident;
	for (i = 0; i < MV7080_FP_SLOTS; i++) {
		if (mv->fp_slot[i].ct == ct)
			s = &mv->fp_slot[i];
		else if (mv->fp_slot[i].ct)
			used++;
		else if (!free)
			free = &mv->fp_slot[i];
	}
	if (s && end) {
		if (!s->dead) {
			s->dead = true;
			kick = true;
		}
		goto out;
	}
	if (!ident || end || (s && s->dead))
		goto out;
	if (!s) {
		if (!free || used >= fp_max_flows ||
		    (ct->status & (IPS_CONFIRMED | IPS_ASSURED | IPS_DYING | IPS_HELPER |
				   IPS_OFFLOAD)) != (IPS_CONFIRMED | IPS_ASSURED) ||
		    (proto == IPPROTO_TCP && ct->proto.tcp.state != TCP_CONNTRACK_ESTABLISHED))
			goto out;
		s = free;
		nf_conntrack_get(&ct->ct_general);
		s->ct = ct;
		s->created = false;
		s->dead = false;
		memset(s->d, 0, sizeof(s->d));
	}
	d = &s->d[dir];
	if (d->prog == ident && d->lif == p->lif && ether_addr_equal(d->dmac, eth) &&
	    ether_addr_equal(d->smac, eth + ETH_ALEN))
		goto out;
	/* usfp drops repeated programs of one direction for 8-16 ms */
	if (d->prog && time_before(jiffies, d->t_prog + msecs_to_jiffies(20)))
		goto out;
	d->want = ident;
	d->lif = p->lif;
	d->mtu = p->ndev->mtu;
	ether_addr_copy(d->dmac, eth);
	ether_addr_copy(d->smac, eth + ETH_ALEN);
	if (!d->pending) {
		d->pending = true;
		kick = true;
	}
out:
	spin_unlock_irqrestore(&mv->fp_lock, flags);
	if (kick)
		mod_delayed_work(system_wq, &mv->fp_work, 0);
	return ident;
}

static u32 mv7080_fp_nhop_idx(unsigned int conn, unsigned int dir)
{
	return conn * 2 + dir;
}

/* struct usfp_fpop_req_program_nhop */
static int mv7080_fp_nhop(struct mv7080_dev *mv, unsigned int conn, unsigned int dir, u16 rev,
			  const struct mv7080_fp_dir *d)
{
	u8 b[32] = {};

	put_unaligned_le32(mv7080_fp_nhop_idx(conn, dir), b);
	b[4] = 1;			/* is_resolved */
	b[5] = rev;			/* nhop_rev_number */
	ether_addr_copy(b + 8, d->dmac);
	ether_addr_copy(b + 14, d->smac);
	put_unaligned_be16(ETH_P_IP, b + 20);
	b[26] = MV7080_NHOP_FLAG_L3;
	b[27] = d->lif;
	put_unaligned_le16(d->mtu, b + 28);
	mv->fp_n_nhop++;
	return mv7080_rpc_cmd(mv, MV7080_RPC_CMD_NHOP_PROGRAM, b, sizeof(b));
}

/* struct usfp_fpop_req_program_mflow: ident, operation, timeout */
static void mv7080_fp_mflow_fill(struct mv7080_dev *mv, u8 *m, unsigned int conn, u16 rev,
				 unsigned int dir, u32 ident)
{
	u32 to = fp_mflow_to;

	if (!to && !mv->fp_pi_ret && mv->fp_pi_len >= 232)
		to = get_unaligned_le32(mv->fp_pi + 196);
	put_unaligned_le32(ident & MV7080_FP_MFLOW_IDENT_MASK, m);
	put_unaligned_le32((MV7080_FP_MF_ACT_FWD << 16) | (dir << 23) |
			   ((fp_bridge_ctl & 0xf) << 24) | (MV7080_FP_MF_ACTIVE << 28), m + 4);
	/* opr_bf.l3_fwd_rev_num = 0, as sent at enable */
	put_unaligned_le32(conn, m + 12);
	/* fw_state_rev_num = 0, as sent at enable */
	put_unaligned_le16(rev, m + 18);
	put_unaligned_le32(mv7080_fp_nhop_idx(conn, dir) | ((u32)(u8)rev << 24), m + 20);
	put_unaligned_le32(to ? to : 10, m + 28);
}

/* struct usfp_fpop_req_flow_create: conn_idx, struct usfp_conn_entry, mflow_valid,
 * two microflows. The NPU's per-connection TCP window check is left off: the
 * host has no live window state to hand over.
 */
static int mv7080_fp_flow_create(struct mv7080_dev *mv, unsigned int conn, struct nf_conn *ct,
				 u16 rev, const struct mv7080_fp_dir *d, const unsigned int *dirs,
				 unsigned int n)
{
	const struct nf_conntrack_tuple *o = &ct->tuplehash[IP_CT_DIR_ORIGINAL].tuple;
	const struct nf_conntrack_tuple *r = &ct->tuplehash[IP_CT_DIR_REPLY].tuple;
	bool snat = ct->status & IPS_SRC_NAT, dnat = ct->status & IPS_DST_NAT;
	u8 b[180] = {};
	unsigned int i;

	put_unaligned_le32(conn, b);
	put_unaligned_le32(rev | ((u32)dnat << 19) | ((u32)snat << 20) |
			   (MV7080_FP_CONN_VERDICT_CUT_THRU << 21) |
			   (MV7080_FP_CONN_VALID << 30), b + 4);
	if (o->dst.protonum == IPPROTO_TCP) {
		spin_lock_bh(&ct->lock);
		/* the host stops seeing the stream, as with a Linux flowtable */
		ct->proto.tcp.seen[0].flags |= IP_CT_TCP_FLAG_BE_LIBERAL;
		ct->proto.tcp.seen[1].flags |= IP_CT_TCP_FLAG_BE_LIBERAL;
		/* seq_chk_on 0, sp_if_seq_chk_fails 1, window scales */
		put_unaligned_le32(BIT(3) | ((u32)ct->proto.tcp.seen[1].td_scale << 16) |
				   ((u32)ct->proto.tcp.seen[0].td_scale << 24), b + 80);
		spin_unlock_bh(&ct->lock);
	}
	if (snat) {
		memcpy(b + 84, &o->src.u3.ip, 4);
		memcpy(b + 92, &r->dst.u3.ip, 4);
		memcpy(b + 102, &o->src.u.all, 2);
		memcpy(b + 106, &r->dst.u.all, 2);
	}
	if (dnat) {
		memcpy(b + 88, &o->dst.u3.ip, 4);
		memcpy(b + 96, &r->src.u3.ip, 4);
		memcpy(b + 100, &o->dst.u.all, 2);
		memcpy(b + 104, &r->src.u.all, 2);
	}
	put_unaligned_le32(n == 2 ? 3 : 1, b + 112);
	for (i = 0; i < n; i++)
		mv7080_fp_mflow_fill(mv, b + 116 + 32 * i, conn, rev, dirs[i], d[dirs[i]].want);
	mv->fp_n_create++;
	return mv7080_rpc_cmd(mv, MV7080_RPC_CMD_FLOW_CREATE_FP, b, sizeof(b));
}

/* Programs what mv7080_fp_tx() queued, reclaims connections that ended (FIN/RST
 * seen, conntrack entry gone, fastpath disabled). Re-arms itself while any
 * connection is held.
 */
static void mv7080_fp_work(struct work_struct *work)
{
	struct mv7080_dev *mv = container_of(to_delayed_work(work), struct mv7080_dev, fp_work);
	struct device *dev = &mv->pdev->dev;
	bool any = false;
	unsigned int i;

	for (i = 0; i < MV7080_FP_SLOTS; i++) {
		struct mv7080_fp_slot *s = &mv->fp_slot[i];
		struct mv7080_fp_dir d[2];
		unsigned int dirs[2], n = 0, k;
		const struct nf_conntrack_tuple *o;
		struct nf_conn *ct;
		unsigned long flags;
		bool created, dead;
		int r_nh = 0, r = 0;
		u16 rev;

		spin_lock_irqsave(&mv->fp_lock, flags);
		ct = s->ct;
		if (!ct) {
			spin_unlock_irqrestore(&mv->fp_lock, flags);
			continue;
		}
		if (!mv->fp_active || nf_ct_is_dying(ct) || nf_ct_is_expired(ct))
			s->dead = true;
		dead = s->dead;
		created = s->created;
		rev = s->rev;
		memcpy(d, s->d, sizeof(d));
		s->d[0].pending = false;
		s->d[1].pending = false;
		spin_unlock_irqrestore(&mv->fp_lock, flags);
		o = &ct->tuplehash[IP_CT_DIR_ORIGINAL].tuple;

		if (dead) {
			u8 rq[8] = {}, rs[64] = {};
			u32 rl = 0;

			if (created) {
				/* struct usfp_fpop_req_conn_reclaim: conn_idx, fp_conn_rev */
				put_unaligned_le32(i, rq);
				put_unaligned_le16(rev, rq + 4);
				r = mv7080_rpc_xfer(mv, MV7080_RPC_CMD_CONN_RECLAIM_FP, rq, sizeof(rq),
						    rs, sizeof(rs), &rl);
				mv->fp_rc_reclaim = r;
				if (r)
					mv->fp_n_err++;
				if (mv->fp_n_reclaim++ < 8)
					dev_info(dev, "fp: reclaim conn=%u rev=%u ret=%d len=%u %*ph\n",
						 i, rev, r, rl, 32, rs);
			}
			spin_lock_irqsave(&mv->fp_lock, flags);
			memset(s, 0, sizeof(*s));
			s->rev = rev + 1;
			spin_unlock_irqrestore(&mv->fp_lock, flags);
			/* not nf_ct_put(): no symbol from the nf_conntrack module, the driver is insmod-ed before it */
			nf_conntrack_put(&ct->ct_general);
			continue;
		}
		any = true;
		for (k = 0; k < 2; k++) {
			if (!d[k].pending)
				continue;
			r = mv7080_fp_nhop(mv, i, k, rev, &d[k]);
			if (r)
				r_nh = r;
			dirs[n++] = k;
		}
		if (!n)
			continue;
		mv->fp_rc_nhop = r_nh;
		if (!created) {
			r = mv7080_fp_flow_create(mv, i, ct, rev, d, dirs, n);
			mv->fp_rc_create = r;
			if (mv->fp_n_create <= 8)
				dev_info(dev,
					 "fp: flow create conn=%u rev=%u proto=%u %pI4:%u -> %pI4:%u status=0x%lx dirs=%u mflow=0x%08x/0x%08x lif=%u/%u nhop ret=%d create ret=%d\n",
					 i, rev, o->dst.protonum, &o->src.u3.ip, ntohs(o->src.u.all),
					 &o->dst.u3.ip, ntohs(o->dst.u.all), ct->status, n,
					 d[0].pending ? d[0].want : 0, d[1].pending ? d[1].want : 0,
					 d[0].lif, d[1].lif, r_nh, r);
		} else {
			for (k = 0; k < n; k++) {
				u8 m[32] = {};
				int r1;

				mv7080_fp_mflow_fill(mv, m, i, rev, dirs[k], d[dirs[k]].want);
				r1 = mv7080_rpc_cmd(mv, MV7080_RPC_CMD_MFLOW_PROGRAM, m, sizeof(m));
				mv->fp_rc_mflow = r1;
				if (r1)
					r = r1;
				if (mv->fp_n_mflow++ < 16)
					dev_info(dev, "fp: mflow program conn=%u dir=%u mflow=0x%08x lif=%u ret=%d\n",
						 i, dirs[k], d[dirs[k]].want, d[dirs[k]].lif, r1);
			}
		}
		if (r || r_nh)
			mv->fp_n_err++;
		spin_lock_irqsave(&mv->fp_lock, flags);
		if (!r)
			s->created = true;
		for (k = 0; k < n; k++) {
			/* on failure too: do not retry on every packet */
			s->d[dirs[k]].prog = d[dirs[k]].want;
			s->d[dirs[k]].t_prog = jiffies;
		}
		spin_unlock_irqrestore(&mv->fp_lock, flags);
	}
	if (any)
		schedule_delayed_work(&mv->fp_work, 2 * HZ);
}

/* fp_active must already be false: every held connection is reclaimed */
static void mv7080_fp_flush(struct mv7080_dev *mv)
{
	unsigned long flags;

	cancel_delayed_work_sync(&mv->fp_work);
	mv7080_fp_work(&mv->fp_work.work);
	cancel_delayed_work_sync(&mv->fp_work);
	spin_lock_irqsave(&mv->fp_lock, flags);
	memset(mv->fp_learn, 0, sizeof(mv->fp_learn));
	spin_unlock_irqrestore(&mv->fp_lock, flags);
}

static void mv7080_fp_apply(struct mv7080_dev *mv, bool en)
{
	__le16 rev = 0;
	__le32 cfg = cpu_to_le32(en ? fp_cfg | MV7080_FP_FW_CFG_OFFLOAD :
				 fp_cfg & ~MV7080_FP_FW_CFG_OFFLOAD);

	if (!en) {
		mv->fp_active = false;
		mv7080_fp_flush(mv);
	}
	if (en) {
		__le32 uid = 0;		/* DFLT_LIVE_UID: connections carry live_uid 0 */

		mv->fp_ret[0] = mv7080_rpc_cmd(mv, MV7080_RPC_CMD_FW_STATE_REV_SET, &rev, sizeof(rev));
		mv->fp_ret[1] = mv7080_rpc_cmd(mv, MV7080_RPC_CMD_FW_L3_FWD_STATE_REV_SET,
					       &rev, sizeof(rev));
		mv->fp_rc_luid = mv7080_rpc_cmd(mv, MV7080_RPC_CMD_ADD_LIVE_UID, &uid, sizeof(uid));
	}
	mv->fp_ret[2] = mv7080_rpc_cmd(mv, MV7080_RPC_CMD_FW_CFG_PARAMS_SET, &cfg, sizeof(cfg));
	mv->fp_cfg_sent = le32_to_cpu(cfg);
	mv->fp_active = en && !mv->fp_ret[0] && !mv->fp_ret[1] && !mv->fp_ret[2];
	dev_info(&mv->pdev->dev,
		 "fp: %s: fw_state_rev ret=%d l3_fwd_rev ret=%d live_uid ret=%d fw_cfg=0x%x ret=%d -> offload %s\n",
		 en ? "enable" : "disable", mv->fp_ret[0], mv->fp_ret[1], mv->fp_rc_luid,
		 mv->fp_cfg_sent, mv->fp_ret[2], mv->fp_active ? "on" : "off");
}

/* Once, before the first LIF: usfp_platform_init() */
static void mv7080_fp_start(struct mv7080_dev *mv)
{
	const u8 *pi = mv->fp_pi;
	u32 n = 0;

	mv->fp_started = true;
	mv->fp_pi_ret = mv7080_rpc_xfer(mv, MV7080_RPC_CMD_PLATFORM_READ, NULL, 0,
					mv->fp_pi, sizeof(mv->fp_pi), &n);
	mv->fp_pi_len = n;
	if (mv->fp_pi_ret || n < 232)
		dev_info(&mv->pdev->dev, "fp: PLATFORM_READ ret=%d len=%u\n", mv->fp_pi_ret, n);
	else
		dev_info(&mv->pdev->dev,
			 "fp: platform '%.64s' version '%.64s' len=%u cores=%u max_ifaces=%u rpc_rings=%u conn=%u nhop=%u mflows=%u caps=0x%x workers=%u\n",
			 pi, pi + 64, n, pi[193], pi[194], pi[195],
			 get_unaligned_le32(pi + 204), get_unaligned_le32(pi + 208),
			 get_unaligned_le32(pi + 224), get_unaligned_le32(pi + 220), pi[230]);
	if (fp_enable)
		mv7080_fp_apply(mv, true);
}

/* rtnl held: re-send the LIF of every running port (L2/L3 follows fp_enable) */
static void mv7080_fp_lif_refresh(struct mv7080_dev *mv)
{
	unsigned int i;

	for (i = 0; i < mv->nports; i++)
		if (netif_running(mv->port_ndev[i]))
			mv7080_port_lif(mv->port_ndev[i], true);
}

static int mv7080_fp_enable_set(const char *val, const struct kernel_param *kp)
{
	int old = fp_enable, r = param_set_int(val, kp);
	struct mv7080_dev *mv;

	if (r)
		return r;
	fp_enable = !!fp_enable;
	if (fp_enable == old)
		return 0;
	rtnl_lock();
	mv = mv7080_fp_mv;
	if (mv && mv->fp_started) {
		/* bridge ports go to L2 before offload is opened, back to L3 after it is closed */
		if (fp_enable)
			mv7080_fp_lif_refresh(mv);
		mv7080_fp_apply(mv, fp_enable);
		if (!fp_enable)
			mv7080_fp_lif_refresh(mv);
	}
	rtnl_unlock();
	return 0;
}

static const struct kernel_param_ops mv7080_fp_enable_ops = {
	.set = mv7080_fp_enable_set,
	.get = param_get_int,
};
module_param_cb(fp_enable, &mv7080_fp_enable_ops, &fp_enable, 0644);
MODULE_PARM_DESC(fp_enable, "1 = enable the NPU fastpath (firewall acceleration): send the usfp start-up fw state / fw cfg commands with FP_FW_CFG_OFFLOAD; 0 = leave the NPU as it boots (all traffic to the host). Writable at runtime; changing it interrupts traffic");

static int mv7080_fp_state_show(struct seq_file *m, void *v)
{
	struct mv7080_dev *mv = m->private;
	const u8 *pi = mv->fp_pi;
	unsigned int i;

	seq_printf(m, "state: %s\n", mv->fp_active ? "active" : "inactive");
	seq_printf(m, "fp_enable: %d fw_cfg sent: 0x%x ret: %d/%d/%d started: %d\n",
		   fp_enable, mv->fp_cfg_sent, mv->fp_ret[0], mv->fp_ret[1], mv->fp_ret[2],
		   mv->fp_started);
	seq_printf(m, "platform_read: ret=%d len=%u\n", mv->fp_pi_ret, mv->fp_pi_len);
	if (!mv->fp_pi_ret && mv->fp_pi_len >= 232) {
		seq_printf(m, "platform: name='%.64s' version='%.64s' asm='%.64s' id=%u cores=%u max_ifaces=%u rpc_rings=%u\n",
			   pi, pi + 64, pi + 128, pi[192], pi[193], pi[194], pi[195]);
		seq_printf(m, "tables: conn=%u nhop=%u fw_rules=%u ipsec_sas=%u mflows=%u caps=0x%x def_mflow_to=%us pfs=%u vfs=%u workers=%u\n",
			   get_unaligned_le32(pi + 204), get_unaligned_le32(pi + 208),
			   get_unaligned_le32(pi + 212), get_unaligned_le32(pi + 216),
			   get_unaligned_le32(pi + 224), get_unaligned_le32(pi + 220),
			   get_unaligned_le32(pi + 196), pi[228], pi[229], pi[230]);
	}
	seq_printf(m, "rx: meta_pkts=%llu flow_id_pkts=%llu last_mflow: id=%u rev=%u valid=%u\n",
		   mv->fp_rx_meta, mv->fp_rx_flow, mv->fp_rx_last_flow & 0x1ffffff,
		   (mv->fp_rx_last_flow >> 25) & 0x3f, mv->fp_rx_last_flow >> 31);
	seq_printf(m, "flows: max=%u bridge_ctl=0x%x tx_echo=%d tx_echo_pkts=%llu\n",
		   fp_max_flows, fp_bridge_ctl & 0xf, fp_tx_echo, mv->fp_tx_echo_pkts);
	seq_printf(m, "rpc: nhop=%u (rc %d) create=%u (rc %d) mflow=%u (rc %d) reclaim=%u (rc %d) live_uid rc %d errors=%u\n",
		   mv->fp_n_nhop, mv->fp_rc_nhop, mv->fp_n_create, mv->fp_rc_create,
		   mv->fp_n_mflow, mv->fp_rc_mflow, mv->fp_n_reclaim, mv->fp_rc_reclaim,
		   mv->fp_rc_luid, mv->fp_n_err);
	for (i = 0; i < MV7080_FP_SLOTS; i++) {
		struct mv7080_fp_slot s;
		struct nf_conntrack_tuple o;
		unsigned long flags;

		spin_lock_irqsave(&mv->fp_lock, flags);
		s = mv->fp_slot[i];
		if (s.ct)
			o = s.ct->tuplehash[IP_CT_DIR_ORIGINAL].tuple;
		spin_unlock_irqrestore(&mv->fp_lock, flags);
		if (!s.ct)
			continue;
		seq_printf(m, "conn %u rev=%u proto=%u %pI4:%u -> %pI4:%u %s%s orig: mflow=0x%08x lif=%u reply: mflow=0x%08x lif=%u\n",
			   i, s.rev, o.dst.protonum, &o.src.u3.ip, ntohs(o.src.u.all),
			   &o.dst.u3.ip, ntohs(o.dst.u.all), s.created ? "programmed" : "pending",
			   s.dead ? " ending" : "", s.d[0].prog, s.d[0].lif, s.d[1].prog, s.d[1].lif);
	}
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(mv7080_fp_state);

/* usfp configure_lif_for_netdev(): fw_fp_add_lif() then update_fp_pport_tbls();
 * on stop the LIF is updated to admin_disabled as usfp does on netdev events.
 * The NPU rejects a second add of a valid LIF (lif_fpop), so re-opening a port
 * sends an update that clears admin_disabled instead.
 */
static void mv7080_port_lif(struct net_device *ndev, bool up)
{
	struct mv7080_port *p = netdev_priv(ndev);
	u8 lif[18] = {};	/* struct usfp_fpop_req_add_update_lif */
	u8 pp[4] = {};		/* struct usfp_fpop_req_update_pport */
	bool l2 = fp_enable && p->lif_l2;
	int r_lif, r_pp = 0;
	u16 mask;

	if (!rpc_lif || !MV7080_NWA_PORT_IS_EXT(p->flags))
		return;
	if (up && !p->mv->fp_started)
		mv7080_fp_start(p->mv);
	if (ndev->mtu < MV7080_LIF_MTU_MIN || ndev->mtu > MV7080_LIF_MTU_MAX) {
		netdev_warn(ndev, "rpc: mtu %u outside the fastpath LIF range, LIF not programmed\n", ndev->mtu);
		return;
	}
	/* index: vlan_id:12 = 0, iface_id:7 */
	put_unaligned_le32((u32)p->lif << 12, lif);
	ether_addr_copy(lif + 4, ndev->dev_addr);
	put_unaligned_le16(ndev->mtu, lif + 10);
	/* fwd_mode:2, admin_disabled:1, offload_disabled:1, rep_pid_mlb:12 */
	/* usfp: L2 for a bridge port, else L3 */
	put_unaligned_le16((l2 ? MV7080_LIF_FWD_MODE_L2 : MV7080_LIF_FWD_MODE_L3) |
			   (up ? 0 : BIT(2)), lif + 12);
	lif[14] = 1;		/* fp_priv.update_mask = LIF_FP_PRIV_MASK_DF, df_enabled 0 */
	mask = !up ? MV7080_LIF_M_ADMIN_DISABLED : p->lif_added ? MV7080_LIF_M_UPDATE : 0xff;
	put_unaligned_le16(mask, lif + 16);
	r_lif = mv7080_rpc_cmd(p->mv, MV7080_RPC_CMD_LIF_ADD_UPDATE, lif, sizeof(lif));
	if (up && mask == 0xff && r_lif == MV7080_SP2FP_RC_INVALID_PARAMETER) {
		/* the NPU still holds this LIF: update it */
		mask = MV7080_LIF_M_UPDATE;
		put_unaligned_le16(mask, lif + 16);
		r_lif = mv7080_rpc_cmd(p->mv, MV7080_RPC_CMD_LIF_ADD_UPDATE, lif, sizeof(lif));
	}
	if (up && !r_lif) {
		p->lif_added = true;
		pp[0] = p->lif;
		put_unaligned_le16(p->tag, pp + 2);
		r_pp = mv7080_rpc_cmd(p->mv, MV7080_RPC_CMD_PPORT_UPDATE, pp, sizeof(pp));
	}
	netdev_info(ndev, "rpc: LIF %s iface_id=%u tag=0x%x mtu=%u %s mask=0x%x ret=%d pport_update ret=%d\n",
		    !up ? "admin-disable" : mask == 0xff ? "add" : "update", p->lif, p->tag,
		    ndev->mtu, l2 ? "L2" : "L3", mask, r_lif, r_pp);
}

static int mv7080_port_open(struct net_device *ndev)
{
	struct mv7080_port *p = netdev_priv(ndev);
	__le32 mtu = cpu_to_le32(ndev->mtu);
	u32 st_mtu, st_mac;
	int r;

	mv7080_port_hw_attr(ndev, MV7080_NWA_ATTR_MTU, &mtu, 4, &st_mtu);
	mv7080_port_hw_attr(ndev, MV7080_NWA_ATTR_MAC, ndev->dev_addr, ETH_ALEN, &st_mac);
	r = mv7080_port_set_state(ndev, 1);
	if (r)
		return r;
	netif_start_queue(ndev);
	mv7080_port_rx_sync(ndev);
	p->lif_l2 = netif_is_bridge_port(ndev);
	mv7080_port_lif(ndev, true);
	netdev_info(ndev, "nwa: rx setup status mtu=%u mac=%u hw_promisc=%d hw_allmulti=%d uc=%u mc=%u\n",
		    st_mtu, st_mac, p->hw_promisc, p->hw_allmulti, p->n_uc, p->n_mc);
	/* pport_dev_open() dev_uc_add()s the MAC to the PF -> agnic_set_rx_mode */
	schedule_work(&p->mv->pf_rx_work);
	return 0;
}

/* pport_dev_stop(): unsync the UC/MC filters, then STATE down */
static int mv7080_port_stop(struct net_device *ndev)
{
	struct mv7080_port *p = netdev_priv(ndev);
	int r;

	netif_stop_queue(ndev);
	cancel_work_sync(&p->rx_work);
	mutex_lock(&p->rx_lock);
	mv7080_port_filt_sync(ndev, MV7080_NWA_ATTR_UC_ADD, MV7080_NWA_ATTR_UC_DELETE,
			      p->uc, &p->n_uc, NULL, 0);
	mv7080_port_filt_sync(ndev, MV7080_NWA_ATTR_MC_ADD, MV7080_NWA_ATTR_MC_DELETE,
			      p->mc, &p->n_mc, NULL, 0);
	mutex_unlock(&p->rx_lock);
	if (p->mv->rpc_ready)
		mv7080_port_lif(ndev, false);
	r = mv7080_port_set_state(ndev, 0);
	schedule_work(&p->mv->pf_rx_work);
	return r;
}

/* pport_set_rx_mode(): promisc/allmulti/mc changes reach the NPU port and the
 * PF. Called with the addr_list_lock held and BH off: only queue the work.
 */
static void mv7080_port_set_rx_mode(struct net_device *ndev)
{
	struct mv7080_port *p = netdev_priv(ndev);

	schedule_work(&p->rx_work);
	schedule_work(&p->mv->pf_rx_work);
}

/* Per-frame TXD flags and vlan_info. */
static u32 mv7080_txd_flags(struct sk_buff *skb, u8 *vlan_info)
{
	int l3_offset = skb_network_offset(skb), ip_hdr_len = 0;
	__be16 l3_proto = vlan_get_protocol(skb);
	u8 l4_proto = 0;
	u32 flags = 0;

	*vlan_info = 0;
	if (skb_vlan_tagged(skb)) {
		*vlan_info = 1;
		if (eth_type_vlan(skb->protocol) && pskb_may_pull(skb, VLAN_ETH_HLEN) &&
		    vlan_eth_hdr(skb)->h_vlan_encapsulated_proto == htons(ETH_P_8021Q))
			*vlan_info = 2;
	}

	/* network header not set: treat as non-ip */
	if (l3_offset < ETH_HLEN) {
		l3_proto = 0;
		l3_offset = 0;
	} else if (l3_proto == htons(ETH_P_IP) &&
		   pskb_may_pull(skb, l3_offset + sizeof(struct iphdr))) {
		ip_hdr_len = ip_hdr(skb)->ihl;
		l4_proto = ip_hdr(skb)->protocol;
	} else if (l3_proto == htons(ETH_P_IPV6) &&
		   pskb_may_pull(skb, l3_offset + sizeof(struct ipv6hdr))) {
		if (skb_network_header_len(skb) > 0)
			ip_hdr_len = skb_network_header_len(skb) >> 2;
		l4_proto = ipv6_hdr(skb)->nexthdr;
	}

	flags |= FIELD_PREP(MV7080_TXD_L3_OFFSET_MASK, l3_offset);
	flags |= FIELD_PREP(MV7080_TXD_IP_HDR_LEN_MASK, ip_hdr_len);
	if (l3_proto == htons(ETH_P_IPV6))
		flags |= MV7080_TXD_L3_IPV6;
	else if (l3_proto != htons(ETH_P_IP))
		flags |= MV7080_TXD_L3_OTHER | MV7080_TXD_GEN_IPV4_CSUM_DIS;
	if (l4_proto == IPPROTO_UDP)
		flags |= MV7080_TXD_L4_UDP;
	else if (l4_proto != IPPROTO_TCP)
		flags |= MV7080_TXD_L4_OTHER | MV7080_TXD_GEN_L4_CSUM_NOT;
	/* no csum offload advertised: checksums are never generated by the NPU */
	if (skb->ip_summed != CHECKSUM_PARTIAL)
		flags |= MV7080_TXD_GEN_L4_CSUM_NOT | MV7080_TXD_GEN_IPV4_CSUM_DIS;
	return flags | MV7080_TXD_SG_SINGLE_ENTRY;
}

static netdev_tx_t mv7080_port_xmit(struct sk_buff *skb, struct net_device *ndev)
{
	struct mv7080_port *p = netdev_priv(ndev);
	struct mv7080_dev *mv = p->mv;
	void __iomem *giu_win = mv->bar0 + MV7080_GIU_WIN_OFFSET;
	u32 dus, cons, used, slot;
	unsigned long flags;
	u8 *buf, *d, vlan_info;
	u32 len, fp_ident;

	if (!mv->dq_txs_virt || !mv->dq_enabled ||
	    (skb->ip_summed == CHECKSUM_PARTIAL && skb_checksum_help(skb)) ||
	    skb_put_padto(skb, ETH_ZLEN) ||
	    skb->len + MV7080_PPORT_TAGLEN > MV7080_DQ_TXSLOT_SZ)
		goto drop;

	fp_ident = mv->fp_active ? mv7080_fp_tx(p, skb) : 0;
	dus = ioread32(giu_win + MV7080_GIU_DEV_USE_SIZE_OFFSET);
	spin_lock_irqsave(&mv->dq_tx_lock, flags);
	cons = ioread32(giu_win + dus + 4 * (MV7080_DQ_IDX_TX_PROD + 1));
	used = (mv->dq_tx_prod + MV7080_DQ_RING_LEN - cons) % MV7080_DQ_RING_LEN;
	if (used >= MV7080_DQ_TXSLOTS) {
		/* ring full: stop the queues and drop this frame */
		mv7080_tx_stop_all(mv);
		spin_unlock_irqrestore(&mv->dq_tx_lock, flags);
		goto drop;
	}
	slot = mv->dq_tx_prod % MV7080_DQ_TXSLOTS;
	buf = mv->dq_txs_virt + slot * MV7080_DQ_TXSLOT_SZ;
	len = skb->len;
	memset(buf, 0, MV7080_PPORT_TAGLEN);
	put_unaligned_be16(p->tag, buf);
	/* the 64 B after the tag is the tx metadata, with md_valid = 1 (no IPsec SA, no flow id) */
	buf[MV7080_PPORT_HLEN] = tx_md_valid;
	if (fp_ident && fp_tx_echo) {
		/* usfp_sp_md.flow: the id this packet was received with */
		put_unaligned_le32(fp_ident, buf + MV7080_PPORT_HLEN + 8);
		mv->fp_tx_echo_pkts++;
	}
	skb_copy_bits(skb, 0, buf + MV7080_PPORT_TAGLEN, len);
	d = mv->dq_tx_virt + mv->dq_tx_prod * MV7080_DQ_RXTX_DESC;
	memset(d, 0, MV7080_DQ_RXTX_DESC);
	put_unaligned_le32(mv7080_txd_flags(skb, &vlan_info), d + 0);
	d[5] = vlan_info << 6;	/* vlan_info:2 is the top of byte 5 */
	put_unaligned_le16(len + MV7080_PPORT_TAGLEN, d + MV7080_DESC_BYTE_CNT);
	put_unaligned_le64(mv->dq_txs_dma + slot * MV7080_DQ_TXSLOT_SZ, d + MV7080_DESC_BUFFER_ADDR);
	put_unaligned_le64(mv->dq_tx_prod + 1, d + 0x18);
	mv->dq_tx_prod = (mv->dq_tx_prod + 1) % MV7080_DQ_RING_LEN;
	wmb();
	iowrite32(mv->dq_tx_prod, giu_win + dus + 4 * MV7080_DQ_IDX_TX_PROD);
	if ((used + 1) >= MV7080_DQ_TXSLOTS)
		mv7080_tx_stop_all(mv);
	spin_unlock_irqrestore(&mv->dq_tx_lock, flags);
	ndev->stats.tx_packets++;
	ndev->stats.tx_bytes += len;
	dev_kfree_skb_any(skb);
	return NETDEV_TX_OK;
drop:
	ndev->stats.tx_dropped++;
	dev_kfree_skb_any(skb);
	return NETDEV_TX_OK;
}

/* Called from the dq poller: deliver a [tag][meta][frame] rx buffer to its mvpN. */
static bool mv7080_port_rx(struct mv7080_dev *mv, const u8 *pkt, u16 len,
			   unsigned int qn, u32 hash)
{
	struct net_device *ndev = NULL;
	struct sk_buff *skb;
	u16 tag;
	unsigned int i;

	if (len < MV7080_PPORT_TAGLEN + ETH_HLEN)
		return false;
	tag = get_unaligned_be16(pkt);
	/* usfp mrvl_cst_set_rx_meta(): the NPU names the microflow it learned */
	if (get_unaligned_le32(pkt + MV7080_PPORT_HLEN) == MV7080_META_FP2SP_MAGIC) {
		mv->fp_rx_meta++;
		if (pkt[MV7080_PPORT_HLEN + 5] & MV7080_META_FP2SP_FLOW_VALID) {
			u32 fl = get_unaligned_le32(pkt + MV7080_PPORT_HLEN + 8);

			mv->fp_rx_last_flow = fl;
			if (mv->fp_active)
				mv7080_fp_learn_rx(mv, pkt + MV7080_PPORT_TAGLEN,
						   len - MV7080_PPORT_TAGLEN, fl);
			if (mv->fp_rx_flow++ < 16)
				dev_info(&mv->pdev->dev,
					 "fp: rx tag=0x%x mflow id=%u rev=%u valid=%u md_valid=0x%02x\n",
					 tag, fl & 0x1ffffff, (fl >> 25) & 0x3f, fl >> 31,
					 pkt[MV7080_PPORT_HLEN + 5]);
		}
	}
	for (i = 0; i < mv->nports; i++) {
		struct mv7080_port *p = netdev_priv(mv->port_ndev[i]);

		if (p->tag == tag) {
			ndev = mv->port_ndev[i];
			break;
		}
	}
	if (!ndev || !(ndev->flags & IFF_UP))
		return false;
	len -= MV7080_PPORT_TAGLEN;
	skb = netdev_alloc_skb_ip_align(ndev, len);
	if (!skb) {
		ndev->stats.rx_dropped++;
		dev_warn_ratelimited(&mv->pdev->dev, "agnic: Failed to alloc rx skb (%p@%u)!\n", skb, i);
		return false;
	}
	skb_put_data(skb, pkt + MV7080_PPORT_TAGLEN, len);
	skb->hash = hash;
	skb_record_rx_queue(skb, qn);
	skb->protocol = eth_type_trans(skb, ndev);
	ndev->stats.rx_packets++;
	ndev->stats.rx_bytes += len;
	netif_rx(skb);
	return true;
}

/* ethtool -S: NWA port counters (PORT_ATTR_GET STATS reply stats[32] at +8) */
static const char mv7080_port_stat_names[MV7080_NWA_CNT_MAX][ETH_GSTRING_LEN] = {
	"good_octets_received", "bad_octets_received", "mac_trans_error",
	"broadcast_frames_received", "multicast_frames_received",
	"frames_64_octets", "frames_65_to_127_octets", "frames_128_to_255_octets",
	"frames_256_to_511_octets", "frames_512_to_1023_octets",
	"frames_1024_to_max_octets", "excessive_collision",
	"multicast_frames_sent", "broadcast_frames_sent", "fc_sent", "fc_received",
	"rx_drop", "undersize", "fragments", "oversize", "jabber",
	"rx_error_frame_received", "bad_crc", "collisions", "late_collision",
	"unicast_frames_received", "unicast_frames_sent", "sent_multiple",
	"sent_deferred", "frames_1024_to_1518_octets", "frames_1519_to_max_octets",
	"good_octets_sent",
};

static int mv7080_port_get_sset_count(struct net_device *ndev, int sset)
{
	return sset == ETH_SS_STATS ? MV7080_NWA_CNT_MAX : -EOPNOTSUPP;
}

static void mv7080_port_get_strings(struct net_device *ndev, u32 sset, u8 *data)
{
	if (sset == ETH_SS_STATS)
		memcpy(data, mv7080_port_stat_names, sizeof(mv7080_port_stat_names));
}

static void mv7080_port_get_stats(struct net_device *ndev, struct ethtool_stats *st, u64 *data)
{
	struct mv7080_port *p = netdev_priv(ndev);
	u8 *rep = kzalloc(MV7080_NWA_REPLY_MAX, GFP_KERNEL);
	int i, r;

	memset(data, 0, MV7080_NWA_CNT_MAX * sizeof(u64));
	if (!rep)
		return;
	r = mv7080_nwa_port_attr_buf(p->mv, false, MV7080_NWA_ATTR_STATS, p->tag, NULL, 0, rep);
	if (r >= 8 + MV7080_NWA_CNT_MAX * 8 && !get_unaligned_le32(rep + 4))
		for (i = 0; i < MV7080_NWA_CNT_MAX; i++)
			data[i] = get_unaligned_le64(rep + 8 + i * 8);
	else
		netdev_warn(ndev, "nwa: STATS get r=%d status=%u\n", r,
			    r >= 8 ? get_unaligned_le32(rep + 4) : 0xffff);
	kfree(rep);
}

/* ethtool ops: each op is one NWA PORT_ATTR get/set */
static int mv7080_port_nwa(struct net_device *ndev, bool set, u32 attr,
			   const void *par, u32 len, u8 *rep)
{
	struct mv7080_port *p = netdev_priv(ndev);
	int r;

	/* int/lag ports: only the pause set exists */
	if (set && !MV7080_NWA_PORT_IS_EXT(p->flags) &&
	    (attr != MV7080_NWA_ATTR_PAUSE || (p->flags & MV7080_NWA_LAG_PORT_FLAG)))
		return -EOPNOTSUPP;
	r = mv7080_nwa_port_attr_buf(p->mv, set, attr, p->tag, par, len, rep);

	if (r < 8)
		return r < 0 ? r : -EIO;
	return get_unaligned_le32(rep + 4) ? -EOPNOTSUPP : 0;
}

static void mv7080_port_modes(unsigned long *dst, u64 m)
{
	int b;

	for (b = 0; b < 64; b++)
		if (m & BIT_ULL(b))
			__set_bit(b, dst);
}

static int mv7080_port_get_ksettings(struct net_device *ndev,
				     struct ethtool_link_ksettings *cmd)
{
	u8 *rep = kzalloc(MV7080_NWA_REPLY_MAX, GFP_KERNEL);
	bool up = netif_running(ndev) && netif_carrier_ok(ndev);

	if (!rep)
		return -ENOMEM;
	cmd->base.speed = SPEED_UNKNOWN;
	cmd->base.duplex = DUPLEX_UNKNOWN;
	cmd->base.port = PORT_TP;
	if (!mv7080_port_nwa(ndev, false, MV7080_NWA_ATTR_SUPP_LINK_MODES, NULL, 0, rep))
		mv7080_port_modes(cmd->link_modes.supported, get_unaligned_le64(rep + 8));
	if (!mv7080_port_nwa(ndev, false, MV7080_NWA_ATTR_ADV, NULL, 0, rep))
		mv7080_port_modes(cmd->link_modes.advertising, get_unaligned_le64(rep + 8));
	if (!mv7080_port_nwa(ndev, false, MV7080_NWA_ATTR_TYPE, NULL, 0, rep))
		cmd->base.port = rep[8];
	if (cmd->base.port == PORT_TP &&
	    !mv7080_port_nwa(ndev, false, MV7080_NWA_ATTR_MDIX, NULL, 0, rep))
		cmd->base.eth_tp_mdix_ctrl = rep[8];
	if (!mv7080_port_nwa(ndev, false, MV7080_NWA_ATTR_KSETTINGS, NULL, 0, rep)) {
		cmd->base.autoneg = rep[8];
		if (up) {
			cmd->base.speed = get_unaligned_le32(rep + 12);
			cmd->base.duplex = rep[16];
		}
	}
	if (up && cmd->base.autoneg &&
	    !mv7080_port_nwa(ndev, false, MV7080_NWA_ATTR_LP_ADV, NULL, 0, rep))
		mv7080_port_modes(cmd->link_modes.lp_advertising, get_unaligned_le64(rep + 8));
	kfree(rep);
	return 0;
}

static int mv7080_port_set_ksettings(struct net_device *ndev,
				     const struct ethtool_link_ksettings *cmd)
{
	u8 *rep = kzalloc(MV7080_NWA_REPLY_MAX, GFP_KERNEL);
	u8 k[12] = {};
	u32 speed = cmd->base.speed;
	int err = 0;

	if (!rep)
		return -ENOMEM;
	if (cmd->base.eth_tp_mdix_ctrl &&
	    mv7080_port_nwa(ndev, true, MV7080_NWA_ATTR_MDIX, &cmd->base.eth_tp_mdix_ctrl, 1, rep)) {
		err = -EOPNOTSUPP;
		goto out;
	}
	if (speed == SPEED_UNKNOWN) {
		if (mv7080_port_nwa(ndev, false, MV7080_NWA_ATTR_SPEED, NULL, 0, rep)) {
			err = -EOPNOTSUPP;
			goto out;
		}
		speed = get_unaligned_le32(rep + 8);
	}
	if (cmd->base.autoneg == AUTONEG_DISABLE &&
	    (!speed || (cmd->base.duplex != DUPLEX_HALF && cmd->base.duplex != DUPLEX_FULL))) {
		err = -EINVAL;
		goto out;
	}
	if (speed > 100 && cmd->base.duplex == DUPLEX_HALF) {
		err = -EOPNOTSUPP;
		goto out;
	}
	k[0] = cmd->base.autoneg;
	put_unaligned_le32(speed, k + 4);
	k[8] = cmd->base.duplex;
	if (mv7080_port_nwa(ndev, true, MV7080_NWA_ATTR_KSETTINGS, k, sizeof(k), rep)) {
		err = -EOPNOTSUPP;
		goto out;
	}
	if (cmd->link_modes.advertising[0] &&
	    !mv7080_port_nwa(ndev, false, MV7080_NWA_ATTR_SUPP_LINK_MODES, NULL, 0, rep)) {
		u64 adv = (u64)cmd->link_modes.advertising[0] & get_unaligned_le64(rep + 8);
		__le64 le = cpu_to_le64(adv | ADVERTISED_Autoneg);

		if (mv7080_port_nwa(ndev, true, MV7080_NWA_ATTR_ADV, &le, 8, rep))
			err = -EOPNOTSUPP;
	}
out:
	kfree(rep);
	return err;
}

static void mv7080_port_get_drvinfo(struct net_device *ndev, struct ethtool_drvinfo *info)
{
	strscpy(info->driver, "Physical Port (PPORT) Support", sizeof(info->driver));
	strscpy(info->version, "0.1", sizeof(info->version));
	strscpy(info->fw_version, "N/A", sizeof(info->fw_version));
}

static void mv7080_port_get_pause(struct net_device *ndev, struct ethtool_pauseparam *pause)
{
	u8 *rep = kzalloc(MV7080_NWA_REPLY_MAX, GFP_KERNEL);

	if (!rep)
		return;
	if (!mv7080_port_nwa(ndev, false, MV7080_NWA_ATTR_PAUSE, NULL, 0, rep)) {
		pause->autoneg = get_unaligned_le32(rep + 8);
		pause->rx_pause = get_unaligned_le32(rep + 12);
		pause->tx_pause = get_unaligned_le32(rep + 16);
	}
	kfree(rep);
}

static int mv7080_port_set_pause(struct net_device *ndev, struct ethtool_pauseparam *pause)
{
	u8 *rep = kzalloc(MV7080_NWA_REPLY_MAX, GFP_KERNEL);
	u8 k[12];
	int err;

	if (!rep)
		return -ENOMEM;
	put_unaligned_le32(pause->autoneg, k);
	put_unaligned_le32(pause->rx_pause, k + 4);
	put_unaligned_le32(pause->tx_pause, k + 8);
	err = mv7080_port_nwa(ndev, true, MV7080_NWA_ATTR_PAUSE, k, sizeof(k), rep);
	kfree(rep);
	if (!err)
		mv7080_port_get_pause(ndev, pause);
	return err;
}

/* NWA fec_algo: 0 none, 1 FC (BaseR), 2 RS, 3 auto; bit7 = active valid, bits6:4 = active */
static const u32 mv7080_fec_map[] = { ETHTOOL_FEC_OFF, ETHTOOL_FEC_BASER,
				      ETHTOOL_FEC_RS, ETHTOOL_FEC_AUTO };

static int mv7080_port_get_fec(struct net_device *ndev, struct ethtool_fecparam *fec)
{
	u8 *rep = kzalloc(MV7080_NWA_REPLY_MAX, GFP_KERNEL);
	int err;

	if (!rep)
		return -ENOMEM;
	err = mv7080_port_nwa(ndev, false, MV7080_NWA_ATTR_FEC, NULL, 0, rep);
	if (!err) {
		u8 v = rep[8];

		fec->fec = mv7080_fec_map[v & 3];
		fec->active_fec = (v & BIT(7)) ? mv7080_fec_map[(v >> 4) & 3] : fec->fec;
	}
	kfree(rep);
	return err;
}

static int mv7080_port_set_fec(struct net_device *ndev, struct ethtool_fecparam *fec)
{
	u8 *rep;
	u8 v;
	int err;

	switch (fec->fec) {
	case ETHTOOL_FEC_OFF:
		v = 0;
		break;
	case ETHTOOL_FEC_BASER:
		v = 1;
		break;
	case ETHTOOL_FEC_RS:
		v = 2;
		break;
	case ETHTOOL_FEC_AUTO:
		v = 3;
		break;
	default:
		return -EINVAL;
	}
	rep = kzalloc(MV7080_NWA_REPLY_MAX, GFP_KERNEL);
	if (!rep)
		return -ENOMEM;
	err = mv7080_port_nwa(ndev, true, MV7080_NWA_ATTR_FEC, &v, 1, rep);
	kfree(rep);
	return err;
}

static int mv7080_port_phys_id(struct net_device *ndev, enum ethtool_phys_id_state state)
{
	u8 *rep, st = state;
	int err;

	if (state == ETHTOOL_ID_ACTIVE)
		return 1;
	rep = kzalloc(MV7080_NWA_REPLY_MAX, GFP_KERNEL);
	if (!rep)
		return -ENOMEM;
	err = mv7080_port_nwa(ndev, true, MV7080_NWA_ATTR_PHY_ID, &st, 1, rep);
	kfree(rep);
	return err;
}

static int mv7080_port_module_info(struct net_device *ndev, struct ethtool_modinfo *mi)
{
	u8 *rep = kzalloc(MV7080_NWA_REPLY_MAX, GFP_KERNEL);
	int err = -EOPNOTSUPP;

	if (!rep)
		return -ENOMEM;
	if (!mv7080_port_nwa(ndev, false, MV7080_NWA_ATTR_TYPE, NULL, 0, rep) &&
	    rep[8] == PORT_FIBRE &&
	    !mv7080_port_nwa(ndev, false, MV7080_NWA_ATTR_MODULE_INFO, NULL, 0, rep)) {
		mi->type = get_unaligned_le32(rep + 8);
		mi->eeprom_len = get_unaligned_le32(rep + 12);
		err = 0;
	}
	kfree(rep);
	return err;
}

static int mv7080_port_module_eeprom(struct net_device *ndev, struct ethtool_eeprom *ee, u8 *data)
{
	u8 *rep = kzalloc(MV7080_NWA_REPLY_MAX, GFP_KERNEL);
	int err;

	if (!rep)
		return -ENOMEM;
	err = (ee->offset + ee->len > 256) ? -EINVAL :
	      mv7080_port_nwa(ndev, false, MV7080_NWA_ATTR_MODULE_EEPROM, NULL, 0, rep);
	if (!err)
		memcpy(data, rep + 8 + ee->offset, ee->len);
	kfree(rep);
	return err;
}

static u32 mv7080_port_get_msglevel(struct net_device *ndev)
{
	struct mv7080_port *p = netdev_priv(ndev);

	return p->msg_level;
}

static void mv7080_port_set_msglevel(struct net_device *ndev, u32 level)
{
	struct mv7080_port *p = netdev_priv(ndev);

	p->msg_level = level;
}

static const struct ethtool_ops mv7080_port_ethtool_ops = {
	.get_sset_count = mv7080_port_get_sset_count,
	.get_strings = mv7080_port_get_strings,
	.get_ethtool_stats = mv7080_port_get_stats,
	.get_link = ethtool_op_get_link,
	.get_link_ksettings = mv7080_port_get_ksettings,
	.set_link_ksettings = mv7080_port_set_ksettings,
	.get_drvinfo = mv7080_port_get_drvinfo,
	.get_module_info = mv7080_port_module_info,
	.get_module_eeprom = mv7080_port_module_eeprom,
	.get_ts_info = ethtool_op_get_ts_info,
	.get_pauseparam = mv7080_port_get_pause,
	.set_pauseparam = mv7080_port_set_pause,
	.get_fecparam = mv7080_port_get_fec,
	.set_fecparam = mv7080_port_set_fec,
	.set_phys_id = mv7080_port_phys_id,
	.get_msglevel = mv7080_port_get_msglevel,
	.set_msglevel = mv7080_port_set_msglevel,
};

static const struct net_device_ops mv7080_port_ops = {
	.ndo_open = mv7080_port_open,
	.ndo_stop = mv7080_port_stop,
	.ndo_start_xmit = mv7080_port_xmit,
	.ndo_set_rx_mode = mv7080_port_set_rx_mode,
};

/* tag=0 and tag=0x8000 are internal placeholder ports (mvp0/mvp5), not external cages;
 * they stay down regardless of the reported link state. */
static bool mv7080_port_is_internal_tag(u32 tag)
{
	return tag == 0 || tag == 0x8000;
}

/* Fascia label per pport tag */
/* usfp programs a bridge port's LIF in L2 mode: follow bridge membership */
static int mv7080_fp_netdev_event(struct notifier_block *nb, unsigned long ev, void *ptr)
{
	struct net_device *nd = netdev_notifier_info_to_dev(ptr);
	struct netdev_notifier_changeupper_info *info = ptr;
	struct mv7080_port *p;

	if (ev != NETDEV_CHANGEUPPER || nd->netdev_ops != &mv7080_port_ops ||
	    !netif_is_bridge_master(info->upper_dev))
		return NOTIFY_DONE;
	p = netdev_priv(nd);
	if (p->mv != container_of(nb, struct mv7080_dev, fp_nb))
		return NOTIFY_DONE;
	p->lif_l2 = info->linking;
	if (fp_enable && netif_running(nd) && p->mv->rpc_ready)
		mv7080_port_lif(nd, true);
	return NOTIFY_DONE;
}

static bool pf_add_vlan;
module_param(pf_add_vlan, bool, 0444);
MODULE_PARM_DESC(pf_add_vlan, "isolation test: send CC_PF_ADD_VLAN(port tag) no-wait for each ext port at registration, as builds up to b28 did");

static void mv7080_port_add_vlan(struct mv7080_dev *mv, u32 tag)
{
	u8 resp[MV7080_MGMT_RESP_LEN];
	u8 req[MV7080_MGMT_DATA_LEN] = {};
	int ret;

	if (!mv->dq_enabled)
		return;
	put_unaligned_le16((u16)tag, req);
	ret = mv7080_mgmt_cmd(mv, MV7080_CC_PF_ADD_VLAN, req, 2, true, resp);
	dev_info(&mv->pdev->dev, "mgmt: CC_PF_ADD_VLAN tag=0x%x sent no-wait ret=%d\n", tag, ret);
}

static void mv7080_port_label(u32 tag, char *buf, size_t len)
{
	static const u8 direct[] = { 0, 9, 12, 10, 11 };

	if (tag >= 1 && tag <= 4)
		snprintf(buf, len, "Port%u", direct[tag]);
	else if (tag >= 0x8100 && tag <= 0x8800 && !(tag & 0xff))
		snprintf(buf, len, "Port%u", (tag >> 8) & 0xf);
	else if (tag == 0x8900 || tag == 0x8a00)
		snprintf(buf, len, "PortF%u", ((tag >> 8) & 0xf) - 8);
	else
		snprintf(buf, len, "internal");
}

static void mv7080_port_netdev_add(struct mv7080_dev *mv, u32 tag, u32 flags, const u8 *mac,
				   u32 max_mtu, bool oper_up, u32 valid_feat, u32 cfg_feat)
{
	struct net_device *ndev;
	struct mv7080_port *p;
	char label[16];

	if (mv->nports >= ARRAY_SIZE(mv->port_ndev) || !is_valid_ether_addr(mac))
		return;
	ndev = alloc_etherdev_mqs(sizeof(*p), 1, MV7080_DQ_MAXRXQ);
	if (!ndev)
		return;
	/* agnic_net_open: netif_set_real_num_tx/rx_queues(); one egress ring,
	 * one rx queue per ingress giu queue (skb_record_rx_queue(qn) must fit)
	 */
	netif_set_real_num_tx_queues(ndev, 1);
	netif_set_real_num_rx_queues(ndev, mv->dq_nq ? mv->dq_nq : 1);
	p = netdev_priv(ndev);
	p->mv = mv;
	p->ndev = ndev;
	p->tag = tag;
	p->flags = flags;
	p->lif = mv->nports;
	p->msg_level = NETIF_MSG_LINK;
	INIT_WORK(&p->rx_work, mv7080_port_rx_work);
	mutex_init(&p->rx_lock);
	strscpy(ndev->name, "mvp%d", sizeof(ndev->name));
	SET_NETDEV_DEV(ndev, &mv->pdev->dev);
	ndev->netdev_ops = &mv7080_port_ops;
	ndev->ethtool_ops = &mv7080_port_ethtool_ops;
	eth_hw_addr_set(ndev, mac);
	ndev->min_mtu = ETH_MIN_MTU;
	ndev->max_mtu = max_mtu ? max_mtu : ETH_DATA_LEN;
	if (register_netdev(ndev)) {
		free_netdev(ndev);
		return;
	}
	mv7080_port_label(tag, label, sizeof(label));
	netdev_info(ndev, "nwa: tag=0x%x is fascia %s (%s ops)\n", tag, label,
		    MV7080_NWA_PORT_IS_EXT(flags) ? "ext" :
		    (flags & MV7080_NWA_LAG_PORT_FLAG) ? "lag" : "int");
	if (oper_up && !mv7080_port_is_internal_tag(tag))
		netif_carrier_on(ndev);
	else
		netif_carrier_off(ndev);
	mv->port_ndev[mv->nports++] = ndev;
	if (pf_add_vlan && MV7080_NWA_PORT_IS_EXT(flags))
		mv7080_port_add_vlan(mv, tag);
	if (nwa_features && MV7080_NWA_PORT_IS_EXT(flags)) {
		u32 feat = (valid_feat | cfg_feat) & MV7080_PPORT_HW_F_MASK;
		u8 *rep = kzalloc(MV7080_NWA_REPLY_MAX, GFP_KERNEL);
		__le32 le = cpu_to_le32(feat);
		int r;

		if (!rep)
			return;
		r = mv7080_nwa_port_attr_buf(mv, true, MV7080_NWA_ATTR_FEATURES, tag, &le, 4, rep);
		netdev_info(ndev, "nwa: FEATURES tag=%u valid=0x%x cfg=0x%x set=0x%x ret=%d status=%u\n",
			    tag, valid_feat, cfg_feat, feat, r,
			    r >= 8 ? get_unaligned_le32(rep + 4) : 0xffff);
		kfree(rep);
	}
}

static void mv7080_port_netdev_remove(struct mv7080_dev *mv)
{
	while (mv->nports) {
		struct net_device *ndev = mv->port_ndev[--mv->nports];

		unregister_netdev(ndev);
		free_netdev(ndev);
	}
}

/* Polls the per-port link state (COMB_PORT_INFO) and mirrors it to the mvpN carrier,
 * logging each change.
 */
static void mv7080_link_work(struct work_struct *work)
{
	struct mv7080_dev *mv = container_of(to_delayed_work(work), struct mv7080_dev,
					      link_work);
	u8 *rep = kzalloc(MV7080_NWA_REPLY_MAX, GFP_KERNEL);
	unsigned int i;

	for (i = 0; rep && i < mv->nports; i++) {
		struct net_device *ndev = mv->port_ndev[i];
		struct mv7080_port *p = netdev_priv(ndev);
		u8 req[16] = {};
		int r;
		bool up;

		if (mv7080_port_is_internal_tag(p->tag)) {
			if (netif_carrier_ok(ndev)) {
				netif_carrier_off(ndev);
				dev_info(&mv->pdev->dev, "nwa: %s tag=%u forced down (internal)\n",
					 ndev->name, p->tag);
			}
			continue;
		}

		/* link state comes from ALL_COMB_PORT_INFO; reply {type, status, {u8 state, u32 speed, stats}} */
		put_unaligned_le32(MV7080_NWA_MSG_ALL_COMB_PORT_INFO, req);
		put_unaligned_le32(1, req + 4);
		put_unaligned_le32(p->tag, req + 12);
		r = mv7080_nwa_cmd(mv, req, sizeof(req), rep, MV7080_NWA_REPLY_MAX);
		if (nwa_debug)
			dev_info(&mv->pdev->dev, "nwa: COMB_INFO tag=0x%x r=%d data=%*phN\n",
				 p->tag, r, r >= 24 ? 16 : 0, rep + 4);
		if (r < 16 || get_unaligned_le32(rep + 4))
			continue;
		up = rep[8] == 1;
		if (up == netif_carrier_ok(ndev))
			continue;
		if (up)
			netif_carrier_on(ndev);
		else
			netif_carrier_off(ndev);
		dev_info(&mv->pdev->dev, "nwa: %s tag=%u link %s\n", ndev->name, p->tag,
			 up ? "up" : "down");
	}
	kfree(rep);
	schedule_delayed_work(&mv->link_work, 2 * HZ);
}

/* Read-only except nwa_port_up: SWITCH_INIT, then per-port oper state, speed
 * and MAC (PORT_ATTR_GET), optionally admin-up and re-read.
 */
static void mv7080_nwa_cmd_test_run(struct mv7080_dev *mv)
{
	struct device *dev = &mv->pdev->dev;
	u8 req[4];
	u8 *rep;
	u32 np, tags[MV7080_NWA_LOG_PORTS], mtus[MV7080_NWA_LOG_PORTS], i;
	u32 pflags[MV7080_NWA_LOG_PORTS];
	u32 vfeat[MV7080_NWA_LOG_PORTS], cfeat[MV7080_NWA_LOG_PORTS];
	int round;
	int rlen;

	rep = kzalloc(MV7080_NWA_REPLY_MAX, GFP_KERNEL);
	if (!rep)
		return;
	put_unaligned_le32(MV7080_NWA_MSG_SWITCH_INIT, req);
	rlen = mv7080_nwa_cmd(mv, req, sizeof(req), rep, MV7080_NWA_REPLY_MAX);
	if (rlen < 12) {
		dev_err(dev, "nwa: SWITCH_INIT failed ret=%d\n", rlen);
		goto out;
	}
	np = min3(get_unaligned_le32(rep + 8), MV7080_NWA_MAX_PORTS,
		  ((u32)rlen - 12) / MV7080_NWA_PORT_SZ);
	dev_info(dev, "nwa: SWITCH_INIT rlen=%d type=%u status=%u ports=%u\n",
		 rlen, get_unaligned_le32(rep), get_unaligned_le32(rep + 4), np);
	if (rlen >= 2020)
		dev_info(dev, "nwa: mux_ifaces=%u mb_magic=0x%08x\n", rep[2012],
			 get_unaligned_le32(rep + 2016));
	np = min(np, MV7080_NWA_LOG_PORTS);
	for (i = 0; i < np; i++) {
		u8 *p = rep + 12 + i * MV7080_NWA_PORT_SZ;

		tags[i] = get_unaligned_le16(p);
		pflags[i] = get_unaligned_le16(p + 2);
		mtus[i] = get_unaligned_le16(p + 4);
		vfeat[i] = get_unaligned_le32(p + 12);
		cfeat[i] = get_unaligned_le32(p + 16);
		dev_info(dev, "nwa: port[%u] tag=%u flags=0x%x max_mtu=%u valid_feat=0x%x cfg_feat=0x%x\n", i,
			 tags[i], get_unaligned_le16(p + 2), get_unaligned_le16(p + 4),
			 vfeat[i], cfeat[i]);
	}
	/* rep is reused below, so tags[] was saved first */
	for (i = 0; i < np; i++) {
		u32 oper = 0, speed = 0;
		u8 mac[6] = {};
		int r;

		r = mv7080_nwa_port_attr(mv, false, MV7080_NWA_ATTR_OPER_STATE, tags[i], 0, rep);
		if (r >= 9 && !get_unaligned_le32(rep + 4))
			oper = rep[8];
		r = mv7080_nwa_port_attr(mv, false, MV7080_NWA_ATTR_SPEED, tags[i], 0, rep);
		if (r >= 12 && !get_unaligned_le32(rep + 4))
			speed = get_unaligned_le32(rep + 8);
		r = mv7080_nwa_port_attr(mv, false, MV7080_NWA_ATTR_MAC, tags[i], 0, rep);
		if (r >= 14 && !get_unaligned_le32(rep + 4))
			memcpy(mac, rep + 8, 6);
		dev_info(dev, "nwa: port tag=%u oper=%u speed=%u mac=%pM\n",
			 tags[i], oper, speed, mac);
		if (nwa_netdev)
			mv7080_port_netdev_add(mv, tags[i], pflags[i], mac, mtus[i], oper == 1,
					       vfeat[i], cfeat[i]);
	}
	if (!nwa_port_up)
		goto out;
	for (i = 0; i < np; i++) {
		int r;

		if (!MV7080_NWA_PORT_IS_EXT(pflags[i]))
			continue;
		r = mv7080_nwa_port_attr(mv, true, MV7080_NWA_ATTR_STATE, tags[i], 1, rep);

		dev_info(dev, "nwa: port tag=%u STATE=up ret=%d status=%u\n", tags[i], r,
			 r >= 8 ? get_unaligned_le32(rep + 4) : 0xffff);
	}
	/* one line per round: oper digit per port in SWITCH_INIT order, '?' = no param */
	for (round = 1; round <= 3; round++) {
		char st[MV7080_NWA_LOG_PORTS + 1] = {};
		bool logged = false;

		msleep(2000);
		for (i = 0; i < np; i++) {
			int r = mv7080_nwa_port_attr(mv, false, MV7080_NWA_ATTR_STATE,
						     tags[i], 0, rep);

			if (r >= 9 && !get_unaligned_le32(rep + 4)) {
				st[i] = '0' + (rep[8] & 7);
				continue;
			}
			st[i] = '?';
			if (!logged && r >= 8) {
				logged = true;
				dev_info(dev, "nwa: oper tag=%u ret=%d type=%u status=%u\n",
					 tags[i], r, get_unaligned_le32(rep),
					 get_unaligned_le32(rep + 4));
			}
		}
		dev_info(dev, "nwa: admin STATE t+%ds: %s\n", round * 2, st);
	}
out:
	if (mv->nports) {
		mv->link_work_active = true;
		schedule_delayed_work(&mv->link_work, 2 * HZ);
	}
	kfree(rep);
}

/* NWA event ring: read-only ack, advance evt_rd_idx to evt_wr_idx so the NPU does not
 * see the ring as full. Content parsing is not implemented. */
static void mv7080_nwa_evt_drain(struct mv7080_dev *mv, void __iomem *nwa_win)
{
	u32 rd = ioread32(nwa_win + MV7080_NWA_REG_EVT_RD_IDX);
	u32 wr = ioread32(nwa_win + MV7080_NWA_REG_EVT_WR_IDX);

	if (rd == wr)
		return;
	dev_info(&mv->pdev->dev, "nwa evt: rd=%u wr=%u, acking (content not parsed)\n",
		 rd, wr);
	iowrite32(wr, nwa_win + MV7080_NWA_REG_EVT_RD_IDX);
}

static void mv7080_nwa_probe_work(struct work_struct *work)
{
	struct mv7080_dev *mv = container_of(to_delayed_work(work),
					      struct mv7080_dev, nwa_probe_work);
	void __iomem *nwa_win = mv->bar0 + MV7080_NWA_WIN_OFFSET;
	unsigned int count;
	u32 v0, v4;

	/* giu must be up before nwa: don't touch the nwa window until giu's bring-up has completed */
	if (!READ_ONCE(mv->giu_ready)) {
		if (++mv->nwa_gate_count > MV7080_NWA_GATE_MAX_POLLS) {
			dev_warn(&mv->pdev->dev,
				 "nwa probe: giu never became ready, not polling nwa\n");
			return;
		}
		if (mv->nwa_gate_count == 1)
			dev_info(&mv->pdev->dev,
				 "nwa probe: waiting for giu facility ready before polling nwa\n");
		schedule_delayed_work(&mv->nwa_probe_work,
				      msecs_to_jiffies(nwa_poll_interval_ms));
		return;
	}

	count = mv->nwa_poll_count;
	v0 = ioread32(nwa_win);
	v4 = ioread32(nwa_win + 4);

	if (count == 0) {
		u8 buf[0x40];
		int i;

		for (i = 0; i < sizeof(buf); i += 4)
			*(u32 *)(buf + i) = ioread32(nwa_win + i);
		print_hex_dump(KERN_INFO, "mv7080 nwa win: ", DUMP_PREFIX_OFFSET,
				16, 4, buf, sizeof(buf), false);

		for (i = 0; i < sizeof(buf); i += 4)
			*(u32 *)(buf + i) = ioread32(mv->bar0 + i);
		print_hex_dump(KERN_INFO, "mv7080 bar0+0: ", DUMP_PREFIX_OFFSET,
				16, 4, buf, sizeof(buf), false);
	}

	if (count == 0 || count % MV7080_DIAG_EVERY_POLLS == 0)
		mv7080_diag(mv);

	if (count == 0 && (mgmt_cmd_test || mgmt_init_test)) {
		mv7080_mgmt_selftest(mv);
		if (mgmt_init_test) {
			mv7080_dq_setup(mv);
			if (mv->dq_q[0].rx_virt) {
				mv->dq_poll_active = true;
				mv7080_ka_wd_start(mv);
				schedule_delayed_work(&mv->dq_poll_work, HZ);
			}
		}
		mv7080_diag(mv);
	}
	if (mgmt_cmd_test && !mgmt_init_test)
		mv7080_notif_drain(mv);

	if (v0 == MV7080_NWA_READY_MAGIC && v4 == MV7080_NWA_READY_LEN) {
		if (!mv->nwa_ready) {
			mv->nwa_ready = true;
			dev_info(&mv->pdev->dev,
				 "nwa facility ready: offset0=0x%08x offset4=0x%08x\n",
				 v0, v4);
			/* One-shot read-only dump of what the target published */
			if (mgmt_cmd_test)
				mv7080_diag(mv);
		}
		if (mgmt_cmd_test && nwa_cmd_test) {
			/* the first NWA message goes out ~6s after the NPU's link-up notification; give up after ~90s */
			bool link = READ_ONCE(mv->giu_link_up);
			bool wait = !link ?
				++mv->nwa_link_wait <= MV7080_NWA_LINK_WAIT_POLLS :
				time_before(jiffies, mv->giu_link_up_at +
					    msecs_to_jiffies(MV7080_NWA_AFTER_LINK_MS));

			if (wait) {
				if (mv->nwa_link_wait == 1)
					dev_info(&mv->pdev->dev,
						 "nwa: holding NWA commands until giu link-up + %ums\n",
						 MV7080_NWA_AFTER_LINK_MS);
				schedule_delayed_work(&mv->nwa_probe_work,
						      msecs_to_jiffies(nwa_poll_interval_ms));
				return;
			}
			if (!link)
				dev_warn(&mv->pdev->dev,
					 "nwa: no giu link-up seen, sending NWA commands anyway\n");
			mv7080_nwa_cmd_test_run(mv);
		}
		return;
	}

	mv->nwa_poll_count = ++count;
	if (count >= nwa_poll_max) {
		dev_warn(&mv->pdev->dev,
			 "nwa facility not ready after %u polls (giu ready): offset0=0x%08x offset4=0x%08x, giving up\n",
			 count, v0, v4);
		return;
	}
	if (count % MV7080_NWA_PROBE_WARN_EVERY == 1)
		dev_info(&mv->pdev->dev,
			 "nwa facility not ready yet (giu ready): offset0=0x%08x offset4=0x%08x, retrying\n",
			 v0, v4);
	schedule_delayed_work(&mv->nwa_probe_work,
			      msecs_to_jiffies(nwa_poll_interval_ms));
}

/* First-VF BAR base masked to the PF BAR size; the target reads it back from the GIU config. */
static int mv7080_vf_bar_off(struct pci_dev *pdev, int bar, u64 size, u64 *off)
{
	int pos = pci_find_ext_capability(pdev, PCI_EXT_CAP_ID_SRIOV);
	int where = pos + PCI_SRIOV_BAR + bar * 4;
	u32 lo = 0, hi = 0;

	if (!pos)
		return -ENODEV;
	pci_read_config_dword(pdev, where, &lo);
	if (lo & PCI_BASE_ADDRESS_MEM_TYPE_64)
		pci_read_config_dword(pdev, where + 4, &hi);
	lo &= PCI_BASE_ADDRESS_MEM_MASK;
	*off = (size - 1) & (((u64)hi << 32) | lo);
	return 0;
}

/* giu bring-up: wait for DEV_READY, allocate and publish the cmd/notif rings, raise
 * HOST_MGMT_READY, wait for DEV_MGMT_READY. Follows the published GPL source (pcie_ep_armada). */
static void mv7080_giu_probe_work(struct work_struct *work)
{
	struct mv7080_dev *mv = container_of(to_delayed_work(work),
					      struct mv7080_dev, giu_probe_work);
	struct device *dev = &mv->pdev->dev;
	void __iomem *giu_win = mv->bar0 + MV7080_GIU_WIN_OFFSET;
	u32 status, dev_use_size;
	unsigned int i;

	status = ioread32(giu_win + MV7080_GIU_STATUS_OFFSET);
	if (!(status & MV7080_GIU_STATUS_DEV_READY)) {
		if (++mv->giu_poll_count >= MV7080_GIU_DEV_READY_RETRIES) {
			dev_warn(dev,
				 "giu: timed out waiting for DEV_READY (status=0x%08x)\n",
				 status);
			return;
		}
		if (mv->giu_poll_count % 100 == 1)
			dev_info(dev, "giu facility not ready yet: status=0x%08x, retrying\n",
				 status);
		usleep_range(MV7080_GIU_DEV_READY_DELAY_US_MIN,
			     MV7080_GIU_DEV_READY_DELAY_US_MAX);
		schedule_delayed_work(&mv->giu_probe_work, 0);
		return;
	}

	dev_info(dev, "giu facility dev-ready, status=0x%08x\n", status);

	dev_use_size = ioread32(giu_win + MV7080_GIU_DEV_USE_SIZE_OFFSET);
	if (dev_use_size + 16 > MV7080_GIU_WIN_SIZE) {
		dev_err(dev, "giu: dev_use_size 0x%x leaves no room for indices\n",
			dev_use_size);
		return;
	}

	{
		u64 vf0 = 0, vf2 = 0;

		if (!mv7080_vf_bar_off(mv->pdev, 0, SZ_1M, &vf0) &&
		    !mv7080_vf_bar_off(mv->pdev, 2, SZ_16M, &vf2)) {
			iowrite64(vf0, giu_win + 0x40);
			iowrite64(vf2, giu_win + 0x48);
			dev_info(dev, "giu: VF BAR offsets bar0=%#llx bar2=%#llx written\n",
				 vf0, vf2);
		} else {
			dev_warn(dev, "giu: SR-IOV VF BAR offsets unavailable\n");
		}
	}

	mv->giu_cmd_ring_virt = dma_alloc_coherent(dev, MV7080_GIU_RING_BYTES,
						    &mv->giu_cmd_ring_dma, GFP_KERNEL);
	if (!mv->giu_cmd_ring_virt) {
		dev_err(dev, "giu: failed to allocate cmd ring\n");
		return;
	}

	mv->giu_notif_ring_virt = dma_alloc_coherent(dev, MV7080_GIU_RING_BYTES,
						      &mv->giu_notif_ring_dma, GFP_KERNEL);
	if (!mv->giu_notif_ring_virt) {
		dev_err(dev, "giu: failed to allocate notif ring\n");
		dma_free_coherent(dev, MV7080_GIU_RING_BYTES, mv->giu_cmd_ring_virt,
				   mv->giu_cmd_ring_dma);
		mv->giu_cmd_ring_virt = NULL;
		return;
	}

	/* Four sequential u32 index slots on the *device's* own BAR (not
	 * host DRAM): cmd producer, cmd consumer, notif producer, notif
	 * consumer -- mirrors agnic_get_q_idx()'s sequential allocation
	 * order (cmd ring set up before notif ring in agnic_setup_mgmt_rings()).
	 */
	iowrite32(0, giu_win + dev_use_size + 0);
	iowrite32(0, giu_win + dev_use_size + 4);
	iowrite32(0, giu_win + dev_use_size + 8);
	iowrite32(0, giu_win + dev_use_size + 12);

	iowrite64(mv->giu_cmd_ring_dma, giu_win + MV7080_GIU_CMD_Q_ADDR_OFFSET);
	iowrite32(dev_use_size + 0, giu_win + MV7080_GIU_CMD_Q_PROD_OFFSET);
	iowrite32(dev_use_size + 4, giu_win + MV7080_GIU_CMD_Q_CONS_OFFSET);
	iowrite32(MV7080_GIU_RING_LEN, giu_win + MV7080_GIU_CMD_Q_LEN_OFFSET);

	iowrite64(mv->giu_notif_ring_dma, giu_win + MV7080_GIU_NOTIF_Q_ADDR_OFFSET);
	iowrite32(dev_use_size + 8, giu_win + MV7080_GIU_NOTIF_Q_PROD_OFFSET);
	iowrite32(dev_use_size + 12, giu_win + MV7080_GIU_NOTIF_Q_CONS_OFFSET);
	iowrite32(MV7080_GIU_RING_LEN, giu_win + MV7080_GIU_NOTIF_Q_LEN_OFFSET);

	/* Make sure all ring info is visible before raising HOST_MGMT_READY,
	 * matches the real driver's own wmb() in agnic_mgmt_set_mgmt_queues().
	 */
	wmb();

	status |= MV7080_GIU_STATUS_HOST_MGMT_READY;
	iowrite32(status, giu_win + MV7080_GIU_STATUS_OFFSET);

	for (i = 0; i < MV7080_GIU_MGMT_READY_RETRIES; i++) {
		status = ioread32(giu_win + MV7080_GIU_STATUS_OFFSET);
		if (status & MV7080_GIU_STATUS_DEV_MGMT_READY)
			break;
		usleep_range(1000, 2000);
	}

	if (!(status & MV7080_GIU_STATUS_DEV_MGMT_READY)) {
		dev_warn(dev, "giu: timed out waiting for DEV_MGMT_READY (status=0x%08x)\n",
			 status);
		return;
	}

	WRITE_ONCE(mv->giu_ready, true);
	dev_info(dev, "giu facility mgmt rings up, status=0x%08x\n", status);
}

static void mv7080_giu_remove(struct mv7080_dev *mv)
{
	struct device *dev = &mv->pdev->dev;

	if (mv->giu_probe_active)
		cancel_delayed_work_sync(&mv->giu_probe_work);
	if (mv->giu_cmd_ring_virt)
		dma_free_coherent(dev, MV7080_GIU_RING_BYTES, mv->giu_cmd_ring_virt,
				   mv->giu_cmd_ring_dma);
	if (mv->giu_notif_ring_virt)
		dma_free_coherent(dev, MV7080_GIU_RING_BYTES, mv->giu_notif_ring_virt,
				   mv->giu_notif_ring_dma);
}

static int mv7080_mvmgmt_init(struct mv7080_dev *mv)
{
	struct device *dev = &mv->pdev->dev;
	struct net_device *ndev;
	int ret;

	mv->mvmgmt_win = mv->ctrl_win + MV7080_MVMGMT_WIN_OFFSET;
	spin_lock_init(&mv->mvmgmt_tx_lock);
	INIT_DELAYED_WORK(&mv->mvmgmt_rx_poll, mv7080_mvmgmt_rx_poll);
	mv7080_mvmgmt_irq_init(mv);

	/* poll indefinitely, warning every ~5s, rather than giving up with -ETIMEDOUT */
	while (ioread32(mv->mvmgmt_win + MV7080_MVMGMT_PATTERN_OFFSET) !=
	       MV7080_MVMGMT_PATTERN_WAIT) {
		dev_warn(dev, "mvmgmt: pattern 0x%08x not yet seen, retrying in %u ms\n",
			 MV7080_MVMGMT_PATTERN_WAIT, MV7080_MVMGMT_PATTERN_WARN_MS);
		/* stay killable so a stuck insmod can be aborted */
		if (msleep_interruptible(MV7080_MVMGMT_PATTERN_WARN_MS)) {
			dev_warn(dev, "mvmgmt: pattern wait interrupted\n");
			return -EINTR;
		}
	}
	iowrite32(MV7080_MVMGMT_PATTERN_ACK,
		  mv->mvmgmt_win + MV7080_MVMGMT_PATTERN_OFFSET);
	dev_info(dev, "mvmgmt: pattern detected, ack sent\n");

	ret = mv7080_mvmgmt_alloc_ring(dev, &mv->mvmgmt_rx);
	if (ret) {
		dev_err(dev, "mvmgmt: rx ring alloc failed: %d\n", ret);
		return ret;
	}
	ret = mv7080_mvmgmt_alloc_ring(dev, &mv->mvmgmt_tx);
	if (ret) {
		dev_err(dev, "mvmgmt: tx ring alloc failed: %d\n", ret);
		mv7080_mvmgmt_free_ring(dev, &mv->mvmgmt_rx);
		return ret;
	}
	dev_info(dev, "mvmgmt: rx/tx rings allocated (%u x %u B descriptors, %u B buffers)\n",
		  MV7080_MVMGMT_RING_CNT, MV7080_MVMGMT_DESC_SIZE, MV7080_MVMGMT_BUF_SIZE);

	mv7080_mvmgmt_publish_rings(mv);
	dev_info(dev, "mvmgmt: rx/tx ring addresses published, trigger cleared\n");

	ndev = alloc_etherdev(0);
	if (!ndev) {
		ret = -ENOMEM;
		goto err_free_rings;
	}
	SET_NETDEV_DEV(ndev, dev);
	strscpy(ndev->name, "mvmgmt%d", sizeof(ndev->name));
	ndev->netdev_ops = &mv7080_mvmgmt_netdev_ops;
	/* Real hardware capture (cap126.txt) confirms mvmgmt0 always uses this
	 * fixed address, not a random one: 00:00:12:13:14:15. Match it exactly
	 * in case the NPU side validates/expects this specific host MAC.
	 */
	eth_hw_addr_set(ndev, (const u8[ETH_ALEN]){ 0x00, 0x00, 0x12, 0x13, 0x14, 0x15 });

	/* the control link runs MTU 9600; buffers are sized to match (MV7080_MVMGMT_BUF_SIZE) */
	ndev->mtu = MV7080_MVMGMT_MTU;
	ndev->max_mtu = MV7080_MVMGMT_MTU;

	ret = register_netdev(ndev);
	if (ret) {
		dev_err(dev, "mvmgmt: register_netdev failed: %d\n", ret);
		free_netdev(ndev);
		goto err_free_rings;
	}
	mv->mvmgmt_ndev = ndev;
	dev_info(dev, "mvmgmt: %s registered, data path armed (Rx poll every %u jiffies)\n",
		 ndev->name, MV7080_MVMGMT_POLL_JIFFIES);
	return 0;

err_free_rings:
	mv7080_mvmgmt_free_ring(dev, &mv->mvmgmt_tx);
	mv7080_mvmgmt_free_ring(dev, &mv->mvmgmt_rx);
	return ret;
}

static void mv7080_mvmgmt_remove(struct mv7080_dev *mv)
{
	struct device *dev = &mv->pdev->dev;

	if (mv->mvmgmt_ndev) {
		unregister_netdev(mv->mvmgmt_ndev);
		free_netdev(mv->mvmgmt_ndev);
		mv->mvmgmt_ndev = NULL;
	}
	mv->mvmgmt_rx_poll_active = false;
	cancel_delayed_work_sync(&mv->mvmgmt_rx_poll);
	if (mv->mvmgmt_irq >= 0) {
		int q;

		for (q = 0; q < MV7080_DQ_MAXRXQ; q++)
			if (mv->rxq_irq[q]) {
				free_irq(mv->rxq_irq[q], mv);
				mv->rxq_irq[q] = 0;
			}
		free_irq(mv->mvmgmt_irq, mv);
		pci_free_irq_vectors(mv->pdev);
		mv->mvmgmt_irq = -1;
	}
	mv7080_mvmgmt_free_ring(dev, &mv->mvmgmt_tx);
	mv7080_mvmgmt_free_ring(dev, &mv->mvmgmt_rx);
}

static void mv7080_remove(struct pci_dev *pdev);

/* debugfs: /sys/kernel/debug/mv7080/<pci-name>/idxwin dumps dev_use_size and idx[0..21]
 * from the mapped BAR0 as "idx[N] (byte_off=OFF) = VAL". */
static int mv7080_idxwin_show(struct seq_file *s, void *unused)
{
	struct mv7080_dev *mv = s->private;
	void __iomem *giu_win = mv->bar0 + MV7080_GIU_WIN_OFFSET;
	u32 dus = ioread32(giu_win + MV7080_GIU_DEV_USE_SIZE_OFFSET);
	int i;

	seq_printf(s, "dev_use_size=%u\n", dus);
	for (i = 0; i < 22; i++) {
		u32 off = dus + 4 * i;

		seq_printf(s, "idx[%d] (byte_off=%u) = %08x\n",
			   i, off, ioread32(giu_win + off));
	}
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(mv7080_idxwin);

static int mv7080_probe(struct pci_dev *pdev, const struct pci_device_id *id)
{
	struct mv7080_dev *mv;
	u16 vendor;
	int ret;

	/* Endpoint may be held in reset; reading BARs in that state can hang
	 * the host, so confirm config space is live before touching BARs.
	 */
	ret = pci_read_config_word(pdev, PCI_VENDOR_ID, &vendor);
	if (ret || vendor == 0xffff) {
		dev_err(&pdev->dev, "device not responding, aborting probe\n");
		return -ENODEV;
	}

	/* No host-side PCI reset here: it does not reach the NPU firmware state; a fresh handshake needs a power cycle. */

	mv = devm_kzalloc(&pdev->dev, sizeof(*mv), GFP_KERNEL);
	if (!mv)
		return -ENOMEM;
	mv->pdev = pdev;
	mutex_init(&mv->nwa_lock);
	mutex_init(&mv->pf_rx_lock);
	INIT_WORK(&mv->pf_rx_work, mv7080_pf_rx_work);
	spin_lock_init(&mv->dq_tx_lock);
	mutex_init(&mv->rpc_lock);
	spin_lock_init(&mv->fp_lock);
	INIT_DELAYED_WORK(&mv->fp_work, mv7080_fp_work);
	INIT_DELAYED_WORK(&mv->link_work, mv7080_link_work);
	dev_info(&pdev->dev, "mv7080 build %s\n", MV7080_BUILD);
	mv->mvmgmt_irq = -1;	/* set before any path can reach mv7080_mvmgmt_remove() */

	ret = pcim_enable_device(pdev);
	if (ret)
		return ret;
	pci_set_master(pdev);

	ret = pcim_iomap_regions(pdev, BIT(0) | BIT(2) | BIT(4), "mv7080");
	if (ret)
		return ret;

	mv->bar0 = pcim_iomap_table(pdev)[MV7080_BAR_MMIO];
	mv->bar2 = pcim_iomap_table(pdev)[MV7080_BAR_CTRL];
	mv->bar4 = pcim_iomap_table(pdev)[MV7080_BAR_DBG];

	dev_info(&pdev->dev, "BAR0 phys 0x%llx len 0x%llx (nwa window needs 0x%x)\n",
		 (unsigned long long)pci_resource_start(pdev, 0),
		 (unsigned long long)pci_resource_len(pdev, 0),
		 MV7080_NWA_WIN_OFFSET + MV7080_NWA_WIN_SIZE);

	mv->debugfs_dir = debugfs_create_dir(pci_name(pdev), NULL);
	if (!IS_ERR_OR_NULL(mv->debugfs_dir))
		debugfs_create_file("idxwin", 0444, mv->debugfs_dir, mv,
				     &mv7080_idxwin_fops);
	if (!IS_ERR_OR_NULL(mv->debugfs_dir))
		debugfs_create_file("fp_state", 0444, mv->debugfs_dir, mv,
				    &mv7080_fp_state_fops);

	ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(36));
	if (ret) {
		dev_err(&pdev->dev, "no usable DMA mask\n");
		return ret;
	}

	pci_save_state(pdev);
	pci_set_drvdata(pdev, mv);
	/* never let the kernel FLR the PF: it would reset the NPU's one-shot handshake state */
	pdev->dev_flags |= PCI_DEV_FLAGS_NO_FLR_RESET;

	ret = mv7080_read_fmap(mv);
	if (ret) {
		dev_warn(&pdev->dev, "facility map not read: %d\n", ret);
		dev_info(&pdev->dev, "mv7080 stage 1 probe complete\n");
		return 0;
	}

	ret = mv7080_handshake(mv);
	if (ret) {
		dev_warn(&pdev->dev, "handshake not completed: %d\n", ret);
		dev_info(&pdev->dev, "mv7080 stage 1 probe complete\n");
		return 0;
	}

	INIT_DELAYED_WORK(&mv->heartbeat_work, mv7080_heartbeat);
	schedule_delayed_work(&mv->heartbeat_work, MV7080_HEARTBEAT_JIFFIES);
	mv->heartbeat_active = true;

	dev_info(&pdev->dev, "mv7080 stage 2 handshake complete, heartbeat running\n");

	ret = mv7080_mvmgmt_init(mv);
	if (ret == -EINTR) {
		mv7080_remove(pdev);
		return ret;
	}
	if (ret)
		dev_warn(&pdev->dev, "mvmgmt not brought up: %d\n", ret);
	else
		dev_info(&pdev->dev, "mv7080 stage 3 mvmgmt rings/netdev up\n");

	/* giu bring-up is scheduled first: giu must complete before nwa */
	INIT_DELAYED_WORK(&mv->giu_probe_work, mv7080_giu_probe_work);
	mv->giu_probe_active = true;
	schedule_delayed_work(&mv->giu_probe_work, msecs_to_jiffies(giu_start_ms));

	INIT_DELAYED_WORK(&mv->nwa_probe_work, mv7080_nwa_probe_work);
	INIT_DELAYED_WORK(&mv->dq_poll_work, mv7080_dq_poll);
	mv->nwa_probe_active = true;
	schedule_delayed_work(&mv->nwa_probe_work,
			      msecs_to_jiffies(giu_start_ms + nwa_after_giu_ms));

	rtnl_lock();
	mv7080_fp_mv = mv;
	rtnl_unlock();
	mv->fp_nb.notifier_call = mv7080_fp_netdev_event;
	if (register_netdevice_notifier(&mv->fp_nb))
		mv->fp_nb.notifier_call = NULL;
	return 0;
}

static void mv7080_remove(struct pci_dev *pdev)
{
	struct mv7080_dev *mv = pci_get_drvdata(pdev);

	if (!mv)
		return;
	if (mv->fp_nb.notifier_call)
		unregister_netdevice_notifier(&mv->fp_nb);
	rtnl_lock();
	if (mv7080_fp_mv == mv)
		mv7080_fp_mv = NULL;
	rtnl_unlock();
	debugfs_remove_recursive(mv->debugfs_dir);
	mv->fp_active = false;
	mv7080_fp_flush(mv);
	mv7080_mvmgmt_remove(mv);
	if (mv->heartbeat_active)
		cancel_delayed_work_sync(&mv->heartbeat_work);
	if (mv->nwa_probe_active)
		cancel_delayed_work_sync(&mv->nwa_probe_work);
	if (mv->link_work_active)
		cancel_delayed_work_sync(&mv->link_work);
	mv->dq_poll_active = false;
	cancel_delayed_work_sync(&mv->dq_poll_work);
	mv7080_ka_wd_stop(mv);
	cancel_work_sync(&mv->pf_rx_work);
	mv7080_port_netdev_remove(mv);
	mv7080_rpc_clean(mv);
	mv7080_dq_teardown(mv);
	mv7080_giu_remove(mv);
	dev_info(&pdev->dev, "mv7080 remove\n");
}

static const struct pci_device_id mv7080_ids[] = {
	{ PCI_DEVICE(MV7080_VENDOR_ID, MV7080_DEVICE_ID) },
	{ }
};
MODULE_DEVICE_TABLE(pci, mv7080_ids);

/* SR-IOV: up to 4 of 8 VFs (device id 7081). pci_enable/disable_sriov() is called
 * explicitly so a failure gives a real errno in dmesg. */
static int mv7080_sriov_configure(struct pci_dev *pdev, int nr_virtfn)
{
	struct device *dev = &pdev->dev;
	struct pci_dev *vfdev = pdev;
	int pos, i, ret;
	u16 max_vfs;

	if (!nr_virtfn) {
		pci_disable_sriov(pdev);
		dev_info(dev, "mv7080: SR-IOV disabled, VFs removed\n");
		return 0;
	}
	pos = pci_find_ext_capability(pdev, PCI_EXT_CAP_ID_SRIOV);
	if (!pos)
		return -EINVAL;
	pci_read_config_word(pdev, pos + PCI_SRIOV_TOTAL_VF, &max_vfs);
	if (nr_virtfn > max_vfs)
		nr_virtfn = max_vfs;

	ret = pci_enable_sriov(pdev, nr_virtfn);
	if (ret) {
		dev_err(dev, "mv7080: pci_enable_sriov(%d) failed: %d\n", nr_virtfn, ret);
		return ret;
	}

	/* VFs must not be FLR-reset either (vfio-pci bind/unbind would otherwise reset them) */
	for (i = 0; i < nr_virtfn; i++) {
		vfdev = pci_get_device(pdev->vendor, MV7080_VF_DEVICE_ID, vfdev);
		if (!vfdev) {
			dev_warn(dev, "mv7080: no VF %04x found to set no-FLR flag\n",
				 MV7080_VF_DEVICE_ID);
			break;
		}
		vfdev->dev_flags |= PCI_DEV_FLAGS_NO_FLR_RESET;
	}
	dev_info(dev, "mv7080: SR-IOV enabled, %d VF(s) active\n", pci_num_vf(pdev));
	return nr_virtfn;
}

static struct pci_driver mv7080_driver = {
	.name     = "mv7080",
	.id_table = mv7080_ids,
	.probe    = mv7080_probe,
	.remove   = mv7080_remove,
	.sriov_configure = mv7080_sriov_configure,
};

module_pci_driver(mv7080_driver);

MODULE_LICENSE("GPL");
MODULE_VERSION(MV7080_BUILD);
MODULE_DESCRIPTION("Stage 1 probe driver for PCI 11ab:7080 (read-only facility map)");
