// SPDX-License-Identifier: GPL-2.0-only
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/slab.h>

#define CCCI_TAG_NAME_LEN_V2 64

struct ccci_tag_v2 {
	char tag_name[CCCI_TAG_NAME_LEN_V2];
	u32 data_offset;
	u32 data_size;
	u32 next_tag_offset;
} __packed;

struct ccci_tag_md_info {
	u64 base_addr;
	u32 size;
	u8 md_id;
	u8 err_no;
	u8 md_type;
	u8 ver;
	u32 reserved[2];
} __packed;

struct ccci_tag_smem_layout {
	u64 base_addr;
	u32 ap_md1_smem_offset;
	u32 ap_md1_smem_size;
	u32 ap_md3_smem_offset;
	u32 ap_md3_smem_size;
	u32 md1_md3_smem_offset;
	u32 md1_md3_smem_size;
	u32 total_smem_size;
	u32 pad;
};

struct ccci_nc_smem_node {
	u32 ap_offset;
	u32 md_offset;
	u32 size;
	u32 id;
};

struct ccci_csmem_item {
	u64 buffer_addr;
	u32 md_offset;
	u32 buffer_size;
	u32 item_cnt;
	u32 pad;
};

static void dump_mmio(const char *label, phys_addr_t phys, const u32 *offs, size_t n)
{
	void __iomem *base = ioremap(phys, 0x1000);
	size_t i;

	if (!base) {
		pr_err("md6771_probe: ioremap(%pa) failed\n", &phys);
		return;
	}
	for (i = 0; i < n; i++)
		pr_info("md6771_probe: %s[0x%03x] = 0x%08x\n",
			label, offs[i], readl(base + offs[i]));
	iounmap(base);
}

static int __init md6771_probe_init(void)
{
	struct device_node *np;
	struct reserved_mem *rmem;
	void *tag_vir;
	u32 offset = 0;
	int i;

	np = of_find_compatible_node(NULL, NULL, "mediatek,ccci_tag_mem");
	if (!np) {
		pr_err("md6771_probe: mediatek,ccci_tag_mem DT node not found\n");
		return -ENODEV;
	}
	rmem = of_reserved_mem_lookup(np);
	of_node_put(np);
	if (!rmem) {
		pr_err("md6771_probe: of_reserved_mem_lookup failed\n");
		return -ENODEV;
	}

	pr_info("md6771_probe: ccci_tag_mem=%pa size=0x%zx\n",
		&rmem->base, (size_t)rmem->size);

	tag_vir = memremap(rmem->base, rmem->size, MEMREMAP_WB);
	if (!tag_vir) {
		pr_err("md6771_probe: memremap failed\n");
		return -ENOMEM;
	}

	for (i = 0; i < 64; i++) {
		const struct ccci_tag_v2 *tag;
		char name[CCCI_TAG_NAME_LEN_V2 + 1];
		const u8 *d;

		if (offset + sizeof(*tag) > rmem->size)
			break;
		tag = (const struct ccci_tag_v2 *)((const u8 *)tag_vir + offset);
		if (!tag->tag_name[0])
			break;

		memcpy(name, tag->tag_name, CCCI_TAG_NAME_LEN_V2);
		name[CCCI_TAG_NAME_LEN_V2] = '\0';
		d = (const u8 *)tag_vir + tag->data_offset;

		pr_info("md6771_probe: tag[%02d] '%s' off=0x%x size=0x%x next=0x%x\n",
			i, name, tag->data_offset, tag->data_size, tag->next_tag_offset);

		if (tag->data_offset + tag->data_size <= rmem->size) {
			if (!strcmp(name, "smem_layout") &&
			    tag->data_size >= sizeof(struct ccci_tag_smem_layout)) {
				const struct ccci_tag_smem_layout *sl = (const void *)d;

				pr_info("md6771_probe:   smem base=0x%llx md1_off=0x%x md1_sz=0x%x md3_sz=0x%x total=0x%x\n",
					sl->base_addr, sl->ap_md1_smem_offset,
					sl->ap_md1_smem_size, sl->ap_md3_smem_size,
					sl->total_smem_size);
			} else if (!strcmp(name, "md_inf") || !strcmp(name, "hdr_tbl_inf")) {
				int cnt = tag->data_size / sizeof(struct ccci_tag_md_info);
				const struct ccci_tag_md_info *mi = (const void *)d;
				int j;

				for (j = 0; j < cnt; j++)
					pr_info("md6771_probe:   [%d] md=%u base=0x%llx sz=0x%x type=%u err=%u ver=%u\n",
						j, mi[j].md_id, mi[j].base_addr, mi[j].size,
						mi[j].md_type, mi[j].err_no, mi[j].ver);
			} else if (!strcmp(name, "md1_bank4_cache_info") &&
				   tag->data_size >= sizeof(struct ccci_csmem_item)) {
				const struct ccci_csmem_item *ci = (const void *)d;

				pr_info("md6771_probe:   csmem addr=0x%llx md_off=0x%x sz=0x%x cnt=%u\n",
					ci->buffer_addr, ci->md_offset, ci->buffer_size, ci->item_cnt);
			} else if (!strcmp(name, "md1_bank4_cache_layout")) {
				int cnt = tag->data_size / sizeof(struct ccci_csmem_item);
				const struct ccci_csmem_item *ci = (const void *)d;
				int j;

				for (j = 0; j < cnt; j++)
					pr_info("md6771_probe:   c_item[%d] id=%u addr=0x%llx md_off=0x%x sz=0x%x\n",
						j, ci[j].item_cnt, ci[j].buffer_addr,
						ci[j].md_offset, ci[j].buffer_size);
			} else if (!strcmp(name, "nc_smem_info_ext")) {
				int cnt = tag->data_size / sizeof(struct ccci_nc_smem_node);
				const struct ccci_nc_smem_node *nc = (const void *)d;
				int j;

				for (j = 0; j < cnt; j++)
					pr_info("md6771_probe:   nc[%d] id=%u ap_off=0x%x md_off=0x%x sz=0x%x\n",
						j, nc[j].id, nc[j].ap_offset, nc[j].md_offset, nc[j].size);
			} else if (tag->data_size == 4) {
				pr_info("md6771_probe:   u32=0x%08x\n", *(const u32 *)d);
			} else if (tag->data_size == 8) {
				pr_info("md6771_probe:   u64=0x%016llx\n", *(const u64 *)d);
			} else {
				print_hex_dump(KERN_INFO, "md6771_probe:   ", DUMP_PREFIX_OFFSET,
					       16, 4, d, min_t(size_t, tag->data_size, 64), true);
			}
		}

		if (!tag->next_tag_offset || tag->next_tag_offset <= offset ||
		    tag->next_tag_offset >= rmem->size)
			break;
		offset = tag->next_tag_offset;
	}

	memunmap(tag_vir);

	{
		static const u32 top_offs[] = { 0x000 };
		static const u32 infra_offs[] = { 0x090, 0x094, 0x0AC, 0x0C8, 0x220, 0x228, 0x250, 0x258, 0x370, 0xF0C };
		static const u32 spm_offs[] = { 0x180, 0x184, 0x320, 0x394, 0x398 };

		dump_mmio("topckgen", 0x10000000, top_offs, ARRAY_SIZE(top_offs));
		dump_mmio("infracfg", 0x10001000, infra_offs, ARRAY_SIZE(infra_offs));
		dump_mmio("spm",      0x10006000, spm_offs, ARRAY_SIZE(spm_offs));
	}

	return 0;
}

static void __exit md6771_probe_exit(void)
{
	pr_info("md6771_probe: unloaded\n");
}

module_init(md6771_probe_init);
module_exit(md6771_probe_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("MT6771 LK CCCI tag and MMIO state probe");
