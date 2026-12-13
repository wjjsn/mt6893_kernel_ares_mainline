#!/usr/bin/env python3
"""Apply API migrations only to the local build copies of MiCode's drivers."""
import pathlib, re, sys
bt=pathlib.Path(sys.argv[1])/'vendor/mediatek/kernel_modules/connectivity/bt/mt66xx/connac2'
(bt/'Kbuild').write_text((bt/'Makefile').read_text().replace('btmtk_main.o btmtk_dbg.o', 'btmtk_main.o btmtk_queue.o btmtk_dbg.o'))
for p in pathlib.Path(sys.argv[1]).rglob('*'):
    if p.suffix not in ('.c','.h') or p.name.endswith('.mod.c'): continue
    orig = p.read_bytes().decode('latin1')
    if p.name == 'ares_conn.c': continue
    s = orig.replace('<asm/unaligned.h>', '<linux/unaligned.h>').replace('<asm/memblock.h>', '<linux/memblock.h>')
    s = s.replace('struct timeval ', 'struct __kernel_old_timeval ').replace('do_gettimeofday(', 'ares_timestamp(')
    s = s.replace('ioremap_nocache(', 'ioremap(').replace('class_create(THIS_MODULE, ', 'class_create(')
    s = re.sub(r'#include [<"](sync_write.h|linux/irqchip/mtk-gic-extend.h)[>"]', '', s)
    s = re.sub(r'\bstrncpy\(', 'ares_strncpy(', s)
    s = re.sub(r'\bstruct timespec\b', 'struct timespec64', s)
    s = re.sub(r'\bstruct sched_param\s*\{[^}]*\};', '', s)
    s = re.sub(r'(?<!#undef pr_fmt\n)#define pr_fmt\(', '#undef pr_fmt\n#define pr_fmt(', s)
    for old,new in [('ktime_to_timespec','ktime_to_timespec64'),('getnstimeofday','ktime_get_real_ts64'),('rtc_time_to_tm','rtc_time64_to_tm'),('del_timer_sync','timer_delete_sync'),('from_timer','timer_container_of'),('del_timer','timer_delete'),('PDE_DATA','pde_data')]:
        s = re.sub(r'\b'+old+r'\(',new+'(',s)
    s = s.replace('dma_zalloc_coherent(', 'dma_alloc_coherent(').replace('of_dma_configure(p_dev->dev, p_dev->dev->of_node);','of_dma_configure(p_dev->dev, p_dev->dev->of_node, true);')
    s = re.sub(r'\bint ((?:mtk_btif|gps_dl|btmtk_btif|mtk_conninfra)_remove\(struct platform_device \*pdev\))',r'void \1',s)
    s = re.sub(r'(void (?:mtk_btif|gps_dl|btmtk_btif|mtk_conninfra)_remove\(struct platform_device \*pdev\)\s*\{.*?\n\})',lambda m:m[0].replace('return 0;', 'return;'),s,flags=re.S)
    def proc(m):
        ops=m[0].replace('struct file_operations','struct proc_ops')
        return re.sub(r'\.(open|read|write|release|poll|lseek|llseek)\b',r'.proc_\1',re.sub(r'\.owner\s*=\s*THIS_MODULE,','',ops))
    s=re.sub(r'struct file_operations (gps_dl_procfs|conninfra_dbg|bt_dbg)_fops\s*=\s*\{[^}]+\}',proc,s)
    if p.name == 'btmtk_irq.c':
        s=s.replace('connsys_log_irq_handler(CONN_DEBUG_TYPE_BT);','pr_debug("BT firmware log IRQ\\n");')
        s=s.replace('void bt_report_hw_error()', '#include "btmtk_main.h"\nvoid bt_report_hw_error(void)')
    if p.name == 'btmtk_btif.h':
        s=re.sub(r'(#define SUPPORT_COREDUMP\s+)\(1\)',r'\g<1>(0)',s)
    if p.name == 'btmtk_main.c':
        # Power up on every open. Linux sets HCI_RUNNING and owns HCI_SETUP.
        s=re.sub(r'static int bt_open\(struct hci_dev \*hdev\)\s*\{.*?\n\}', 'static int bt_open(struct hci_dev *hdev)\n{\n\treturn bt_setup(hdev);\n}',s,flags=re.S)
        s=re.sub(r'hdev->setup\s*= bt_setup;', '',s)
        s=re.sub(r'#if BLUEDROID\n#if \(LINUX_VERSION_CODE.*?#endif\s*// BLUEDROID','',s,flags=re.S)
        s=s.replace('memcpy(skb_push(skb, 1), &bt_cb(skb)->pkt_type, 1);','if (skb_cow_head(skb, 1)) return -ENOMEM;\n\t*(u8 *)skb_push(skb, 1) = bt_cb(skb)->pkt_type;')
    if p.name == 'btmtk_main.c' and '#endif\nint32_t btmtk_send_data' not in s:
        s=s.replace('int32_t btmtk_send_data(', '#endif\nint32_t btmtk_send_data(').replace('void btmtk_register_rx_event_cb(', '#if (USE_DEVICE_NODE == 1)\nvoid btmtk_register_rx_event_cb(')
    if p.name == 'btmtk_mt66xx.c':
        s=s.replace('btmtk_send_utc_sync_cmd();','pr_debug("BT dedicated log disabled\\n");')
    if p.name == 'btmtk_btif_main.c':
        s=s.replace('\tbtmtk_allocate_hci_device(g_bdev, HCI_UART);','')
        s=s.replace('\tconninfra_sub_drv_ops_register(CONNDRV_TYPE_BT, &bt_drv_cbs);','\tif (btmtk_allocate_hci_device(g_bdev, HCI_UART)) return -ENODEV;\n\treturn conninfra_sub_drv_ops_register(CONNDRV_TYPE_BT, &bt_drv_cbs);')
        s=s.replace('fw_log_bt_init(g_bdev->hdev);','').replace('fw_log_bt_exit();','')
        s=re.sub(r'static struct notifier_block bt_fb_notifier;.*?fb_unregister_client\(&bt_fb_notifier\);\s*}', 'void bt_report_hw_error(void);',s,flags=re.S)
        s=re.sub(r'btmtk_fb_notify_(un)?register\(\);','',s)
        s=s.replace('#include "connectivity_build_in_adapter.h"','#include <linux/sched/debug.h>').replace('KERNEL_show_stack(g_btif_rxd_thread, NULL);','sched_show_task(g_btif_rxd_thread);')
    s=s.replace('sched_setscheduler(', 'ares_scheduler(')
    if p.name == 'consys_reg_util.h':
        s=re.sub(r'#define GENMASK\(h, l\).*?\n[^\n]+','',s)
    if p.name == 'mt6893_pos.c':
        s=s.replace('const static','static const')
        s=s.replace('consys_spi_read(SYS_SPI_TOP, ATOP_CHIP_ID, &adie_id);', 'if (consys_spi_read(SYS_SPI_TOP, ATOP_CHIP_ID, &adie_id) || (adie_id >> 16) != 0x6635) return -ENODEV;')
    s=s.replace('ktime_get_ts(', 'ktime_get_ts64(')
    if p.name == 'gps_dl_config.h':
        s=s.replace('GPS_DL_GET_RSV_MEM_IN_MODULE (0)', 'GPS_DL_GET_RSV_MEM_IN_MODULE (1)')
        s = re.sub(r'(#define GPS_DL_SET_EMI_MPU_CFG\s+)\(1\)', r'\g<1>(0)',s)
    if p.name == 'gps_dl_linux_plat_drv.c':
        s=s.replace('p_entry->length);\n\t\tokay = true;', 'p_entry->length);\n\t\tokay = !!p_entry->host_virt_addr;')
        s=s.replace('\tgps_dl_device_context_init();\n\n\treturn 0;', '''\tif (gps_dl_device_context_init()) {
        p_each_dev0->private_data = NULL;
        p_each_dev1->private_data = NULL;
        return -EIO;
    }
    return 0;''')
        s=s.replace('struct resource *irq;', 'int irq;')
        s=s.replace('\tgps_dl_get_reserved_memory(&pdev->dev);', '\tif (gps_dl_get_reserved_memory(&pdev->dev) || !gGpsRsvMemPhyBase || gGpsRsvMemSize != SZ_1M) return -EINVAL;')
        s=re.sub(r'irq = platform_get_resource\(pdev, IORESOURCE_IRQ, i\);.*?gps_dl_irq_set_id\(i, irq->start\);', '''irq = platform_get_irq(pdev, i);
        if (irq < 0) return irq;
        gps_dl_irq_set_id(i, irq);''',s,flags=re.S)
        s=re.sub(r'\tgps_dl_get_iomem_by_name\(pdev, "(conn_infra_base|conn_gps_base)", ([^;]+)\);',r'\tif (!gps_dl_get_iomem_by_name(pdev, "\1", \2)) return -ENODEV;',s)
    if p.name == 'gps_dl_linux.c':
        s=s.replace('sys_irq_flags, p_irqs[i].cfg.name, &p_irqs[i]);', 'sys_irq_flags | IRQF_NO_AUTOEN, p_irqs[i].cfg.name, &p_irqs[i]);')
        s=s.replace('gps_dl_irq_mask(irq_id, GPS_DL_IRQ_CTRL_FROM_THREAD);','/* IRQF_NO_AUTOEN: no IRQ before the first power-on. */')
        s=s.replace('continue; /* not stop even fail */','gps_dl_linux_irqs_unregister(p_irqs, i);\n\t\t\treturn i_ret;')
    if p.name in ('gps_each_device.h', 'gps_data_link_devices.c'):
        s=s.replace('void gps_dl_device_context_init(void)', 'int gps_dl_device_context_init(void)')
        s=s.replace('\tgps_dl_linux_irqs_register(gps_dl_irq_get(0), GPS_DL_IRQ_NUM);','\treturn gps_dl_linux_irqs_register(gps_dl_irq_get(0), GPS_DL_IRQ_NUM);')
        s=s.replace('\tgps_dl_ctx_links_init();','\tif (!gps_dl_reserved_mem_is_ready() || gps_dl_ctx_links_init()) return -ENOMEM;')
        s=s.replace('\tgps_dl_irq_init();','\tif (gps_dl_irq_init()) return -EIO;')
        s=s.replace('\tgps_dl_procfs_setup();','\tgps_dl_procfs_setup();\n\treturn 0;')
    if p.name == 'gps_dl_power_ctrl.c' and '/* Ares power guard */' not in s:
        s=s.replace('\twakeup_okay = gps_dl_hw_gps_force_wakeup_conninfra_top_off(true);','\t/* Ares power guard */\n\tif (!g_gps_conninfa_on || !(g_conn_user & BIT(link_id))) return -EHOSTDOWN;\n\twakeup_okay = gps_dl_hw_gps_force_wakeup_conninfra_top_off(true);',1)
        s=s.replace('\t\tg_conn_user &= ~(1UL << link_id);','\t\tif (!(g_conn_user & BIT(link_id))) return 0;\n\t\tg_conn_user &= ~(1UL << link_id);')
    if p.name == 'gps_each_device.c' and 'if (!dev->private_data)' not in s:
        s=s.replace('filp->private_data = dev; /* for other methods */','if (!dev->private_data) return -ENODEV;\n\tfilp->private_data = dev; /* for other methods */',1)
    if p.name == 'gps_each_device.c':
        s=s.replace('gps_each_link_read(link_id, &dev->i_buf[0], count)', 'gps_each_link_read(link_id, dev->i_buf, min_t(size_t, count, sizeof(dev->i_buf)))')
    if 'btif' in p.parts:
        s=s.replace('\thal_btif_clk_get_and_prepare(pdev);','\treturn hal_btif_clk_get_and_prepare(pdev);')
        # VFIFOs use dma_alloc_coherent, so only ordering (not cache maintenance) is needed.
        s=s.replace('__dma_flush_area((void *)p_buf, buf_len);','dma_wmb();').replace('__dma_unmap_area((void *)p_buf, buf_len, DMA_FROM_DEVICE);','dma_rmb();')
        s = s.replace('#include <mtk_io.h>', '#include <linux/io.h>').replace('#include <mtk_lpae.h>', '')
        s = re.sub(r'if \(enable_4G\(\)\)\s+hal_btif_.._dma_vff_set_for_4g\(\);\s+else \{','{',s)
        s = re.sub(r'mt_irq_dump_status\(([^)]+)\);', r'pr_debug("BTIF irq=%u\\n", \1);',s)
    if s != orig: p.write_bytes(s.encode('latin1'))
