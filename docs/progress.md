# Canopus 实施进度

> 2026-10-14 起任务进度的唯一来源是 [`refactor-plan.md`](refactor-plan.md)；本文只保留能力状态与历史记录。

权威进度追踪位于两份文档：

- 任务进度追踪区：[`architecture.md`](archive/architecture.md) §23。
- P0/P1/P2 强制整改状态（每个 CAN-P?-??? ID 的 OPEN / BLOCKED-EVIDENCE /
  HOST-FIXED / CLOSED-GATED / CLOSED）：[`native-manager-ui-plan.md`](native-manager-ui-plan.md) §15。

本文档是轻量索引，不与上述权威表重复。任何"预计通过"不得写成"已通过"。

## 当前 UI 接口边界

Toast API 已按用户要求移除，原节点编号 11 与能力位 16 停用，其余 UI ABI 编号不变。本文及既有证据中的 Toast 结果属于移除前的历史，不代表当前可用能力；其余能力状态不变。

## 原生投递能力边界（2026-10-17）

- 原生 `.canopus` CPC2 分块暂存、回执校验与 host 测试：host implemented。
- .043 / .155 SRAM L2 回调与加密 ABI：static recovered；普通构建自动包含对应 target 的后端，不需要额外启用参数。双 owner 后端将 UI 命令处理与 Bluetooth 任务的响应发送分开，避免跨 NuttX task-group 写蓝牙 fd。
- Band 11 `.155`：生产安装器 bootstrap、真实 AstroBox core 加密 L2 原生 `.canopus` 安装与模块列表查询已在 Mirage 通过（2026-10-17，仅 emulator 证据）。待打包目录随普通构建包含通信后端。`.043` 的独立原生安装已通过，但完整 fresh-device smoke 的 phone flow 尚未闭环。
- 相关符号保持 restricted / PENDING / not_probed；没有提升为 device verified 或 production approved。
- 快应用容器、快应用目录和列表管理方案已撤销；历史验证记录不作为新数据面证据。

## 四款固件的快速静态适配（2026-10-24，仅静态）

- 新增 exact target（全部记录 `restricted` / `PENDING` / `not_probed`，无批准、无能力状态）：
  - `xiaomi-band-9-3.1.32`（n66，SHA `9c02dab4…3264`）：从 tag `band9-frozen` 恢复 143 条精确记录，原 40 条 APPROVED/managed 全部降为 restricted/PENDING；
  - `xiaomi-band-9-pro-3.1.190`（n67cn，SHA `3e264bc2…f82f`）：从 3.1.175 包移植，20,956 个互唯一种子，123 条函数中 108 条 STATIC_RECOVERED、15 条 CANDIDATE；
  - `xiaomi-band-10-3.1.28`（o66tc，SHA `fb726472…8845`）：从 Band 9 3.1.32 包移植，47 条 STATIC_RECOVERED、92 条 CANDIDATE、3 条 FORBIDDEN；
  - `redmi-watch-6-3.100.043`（p65，SHA `a19b6014…5858`）：从 Band 10 Pro `.043` 包移植，仅接受函数体相等且有调用/位置支撑的记录，其余保持 CANDIDATE。
- 生成物可重建（`canopus target generate --all --check` 9/9），`generated_stability` 18/18 通过。四者的 loader 均标注为 Band-11 风格 Lua-owned staged loader（无 `insmod`、无 Lua `os.execute` 恢复），但 stage1/stage2、installer staging 与设备/模拟器验证尚未实现；`loader/README.md` 写明边界。
- **UI family**：Band 9 / Band 9 Pro / Band 10 是 LVGL v8，需要专门的 v8 Manager 后端（旧的 v8 后端随 `band9-frozen` 删除）；Band 11 / Band 10 Pro / REDMI Watch 6 是 LVGL v9。
- 四个 target 均生成 `canopus-target-generated` Rust 绑定与 feature（限制记录不生成 public typed wrapper）；未提升任何能力状态。
- 2026-10-25 起 Band 9 / Band 9 Pro 已从静态包推进到可构建链路：新增显式 `static_test_abi`（只为 restricted STATIC_RECOVERED 记录生成地址常量，生成头标注 `CANOPUS_SUP_STATIC_TEST_ABI`，不是批准）；恢复 LVGL v8 Manager 后端与 Band 9 staged loader（stage1/stage2、ELF32 loader、installer 资源）。`.32` Supervisor 112,876 B、`.190` 112,976 B，均 verifier PASS（0 undefined）；`.32` stage1/stage2 417/3,524 B，`.190` 421/3,544 B。v8 的模块 Launcher/通知服务入口仍 fail-closed。
- Mirage（2026-10-25，emulator 证据）：Band 9 必须使用**完整固件包**（只导 `vela_ap.bin` 时 system/resource 分区为空，屏幕全黑）。完整 `n66cn_v3.1.32_full_489f2050`（AP SHA 与 target 相同）已导入；安装器表盘需用打了 `scripts/emu/band11/facetory-lua-layer.patch` 的 Facetory、protocol `0x0800` 打包。**Run 已完整通过**：stage0 → stage1 → stage2 → Supervisor → `/dev/canopus` 注册 → CPC2 INSTALL 0/2、RESTORE_AFTER_BOOT、INSTALL 1/2 全部 result 5，`/data/canopus/registry.bin` 写入 `CDR1`。证据 `EVID-EMU-9132-001`。
- 同轮修复：`register_driver` 原记录指向 inode type 7（`0xc4e38ce`），`/dev/canopus` open 返回 ENOSYS；正确字符驱动注册是 type 1 的 `0xc4f7c40`（`EVID-ABI-9132-REGISTER-001`）。stage0 cave 从 `0x200CB400`（运行时日志缓冲，读到 "tsig"）移到同一 gap 内的 `0x200D0000`；Supervisor 常驻镜像 149,866 B 从 Kmem 改为 Umem 分配并经默认 map 执行（运行时 MPU region 已几乎用尽）。v8 身份 guard 接受 build.prop 行尾 LF。
- Band 9 Pro `.190`：**Mirage 端到端通过**（2026-10-25，仅 emulator 证据，`EVID-EMU-9190-001`）。Supervisor 112,924 B / 149,922 resident，verifier PASS；stage1/2 413/3,580 B。Run 完成 cave stage0 → stage1 → stage2 → Supervisor → `/dev/canopus` 注册 → CPC2 INSTALL 0/2、RESTORE_AFTER_BOOT、INSTALL 1/2（全部 result 5），`registry.bin` = `CDR1`，`install_info_v1.db` 含 `com.canopus.manager`。修复：VFS/app/LVGL 记录按 3.1.32 重新匹配（原 3175 移植地址错误，`EVID-PORT-9190-CORRECT`）；`kmem_malloc` 改回 kmm 描述符的 `0xc0f11f4`；cave trampoline 保存并恢复 LR；v8 app 描述符改用 3.1.190 布局（回调 +0x1c，`-DCANOPUS_MGR_APPINFO_190`）；profile 使用 `entry_mode = "cave"`。真机验证仍 pending。
- Band 10 o66 `.28`：**Mirage 端到端通过**（2026-10-25，仅 emulator 证据，`EVID-EMU-1028-001`）。Supervisor 112,956 B / 149,954 resident，verifier PASS；stage1/2 425/3,580 B。AUTORUN 跑完 cave stage0 → stage1 → stage2 → Supervisor → `/dev/canopus` → CPC2 全部 result 5（页面显示 `Run completed`），`registry.bin` = `CDR1`；Supervisor target record 的 identity/app_install/launcher_add 均为 0，Manager 应用已注册。修复：`app_install` 改为 `0xc4737e8`、`unregister_driver` 改为 `0xc3938c0`（`EVID-PORT-1028-CORRECT`）；v8 app 描述符改用 3.1.28 布局（回调 +0x1c、hidden +0x3c、0x40 字节，`CANOPUS_MGR_APPINFO_1028`）；cave trampoline 保存 LR。该固件 Lua 表盘仍不派发按钮触摸（本次由 AUTORUN 驱动）。LVGL v8 object creator 已于 2026-10-25 消歧（`EVID-STATIC-1028-V8-001`）：`lv_obj_create` 是 `0xc2bc5b8`（`lv_obj_class` 在 `0x2c686a74`，经 `lv_label_class.base_class` 追到；调用 `lv_obj_class_create_obj` `0xc2b9734` + `lv_obj_class_init_obj` `0xc2bc534`），原记录 `0xc127924` 是字符串拷贝辅助函数；v8 backend 改为两参数调用（第二参数传 0，与 `lv_label_create` 一致）。同一轮还修好两处只影响构建的回归：`.32` app 描述符缺了开头三个字段（n66 Supervisor 静态断言失败）、`image_region_size` 只在 `CANOPUS_BAND9_IMAGE_MPU_LEASE` 下使用（其余 band-9 家族构建报 `-Wunused-function`）。**Manager 页面仍未在设备上打开验证。** 2026-10-25 用固件的 `/log` 确认了根因链：安装器从表盘页跑 Run 时，固件打 `[launcher] launcher_page_insert_icon: launcher UI not created`，`launcher_page_insert_icon`（o66 `0xc29b21c`）此时直接返回，所以 Manager 只进了 app registry、没进 launcher 列表；紧接着调用 `launcher_reset_order_info`（`0xc4fc508`，它不检查 launcher UI 是否存在）会让下一次打开 launcher 复位整机。已修（commit `1bc1e8a`）：v8 安装不再调用 order reset，装完设备保持运行、Run 显示 `Run completed`。剩下的一环是从表盘页 `page_goto` 推 Manager 页同样会复位（OPEN_MANAGER 实验，代码已撤回），而 OPEN_MANAGER 若走 launcher 又需要条目先存在。下一步二选一：把 launcher 条目改到「launcher UI 创建之后」再插入（需要 hook 或延迟重试），或逐项核对 v8 页面创建路径（`FW_LV_PAGE_TITLE_CREATE`、`FW_LV_LABEL_CREATE` 等）为何在 push 时 fault。下一步（已开始核对）：v8 的 LVGL 记录里至少还有三条是错的——`FW_LV_IMAGE_CREATE 0xc3269f5` 实际是单例 getter、`FW_LV_BAR_CREATE 0xc392c89` 实际是字段释放函数、`FW_LV_EVENT_ADD 0xc20dfbd` 实际是绘制例程，三者都会让 Manager 页 on_create 立刻 fault，这和「从表盘页 page_goto 复位」的现象一致；对照实体调用点已确认可用的是 `lv_obj_create 0xc2bc5b8`、`lv_label_create 0xc347b8c`、`lv_obj_set_size 0xc2bcc22`、`lv_obj_add_flag 0xc2bb826`、`lv_obj_clear_flag 0xc2bb8b2`、`lv_obj_align_to 0xc2bd39c`、`lvx_page_title_create 0xc4f9364`，`lv_event_add` 的候选是 `0xc2b7c40`（insert_icon 里以 (obj, cb, code, data) 调用）。把这些地址在 o66 上逐条核实后，Manager 页在 v8 上才有打开的可能。 已核实并修正（commit `6f6bd8f`）：`lv_obj_add_event_cb 0xc2b7c40`、`lv_img_create 0xc22d4f4`、`lv_bar_create 0xc341d04`；`lv_image_set_src 0xc34ce10`、`lv_label_set_text 0xc34db6c`、`lv_bar_set_range/set_value 0xc341e18/0xc341da4` 经实体断言/调用点确认无误。**仍缺的一环**：o66 的 `FW_ACTIVITY_NAVIGATE 0xc44d504` 其实是 `show_app`（pagemanager 的 show_app/prelaunch 检查），不是 page_goto；用打包 key `0x00CA0000` 调它返回 page == NULL（日志可见），设备不再复位但页面不会打开——说明还差 v8 的页面 key/切换 API（`off_20081420[19]` 的 page lookup + `sub_C4E0208`/`sub_C44B3A4` 的 push，或 launcher 点击时用的 44 字节过渡描述符 `sub_C44EB9C`）。 日志时序还表明：`[launcher] launcher_page_insert_icon: launcher UI not created` 出现在启动阶段，而 launcher 的 UI handle（`0x200ab2ec`）只有在用户真正打开应用列表后才会被创建——  2026-10-25 又验证了触发机制：`lvgl.Timer` 在 v8 绑定上可用（表盘实测逐秒 tick），据此实现过 `CANOPUS_CMD_PUBLISH_LAUNCHER` + 表盘每 5 秒轮询的版本（后端先读 launcher UI handle `0x200ab2ec` 再 `launcher_load_app_info`/`launcher_page_insert_icon`），能编译、表盘轮询工作正常（状态显示 `publish: 7` = 尚未就绪），但始终没能把 launcher UI 打开到可发布的那一步——Mirage o66 的息屏/触摸时序在长按选择表盘→上滑进应用列表这条路上反复失败。该版本未提交、已回滚，避免把未验证的发布路径留在仓库里。另：v8 Manager 页用到的 LVGL 条目到 `6f6bd8f` 为止已全部在精确 IDB 上核对过——`lv_obj_create 0xc2bc5b8`、`lv_label_create 0xc347b8c`、`lv_label_set_text 0xc34db6c`、`lv_obj_set_size 0xc2bcc22`、`lv_obj_add_flag 0xc2bb826`、`lv_obj_clear_flag 0xc2bb8b2`、`lv_obj_align_to 0xc2bd39c`、`lv_obj_add_event_cb 0xc2b7c40`、`lv_img_create 0xc22d4f4`、`lv_image_set_src 0xc34ce10`、`lv_bar_create 0xc341d04`、`lv_bar_set_range 0xc341e18`、`lv_bar_set_value 0xc341da4`、`lvx_page_title_create 0xc4f9364`；剩下的未知项是 launcher 条目与 app 页导航，不是控件地址。
- LVGL v8 Manager 页面在 o66 上画出来了（2026-10-25，仅 Mirage/emulator 证据，`EVID-STATIC-1028-V8-002` 记录字体证据）。三个条件：① v8 后端必须声明 `CANOPUS_UI_CAP_NAVIGATION_HEADER`，否则 `canopus_ui_navigation_page` 返回 `ERR_UNSUPPORTED`、整棵树提交失败、页面 `on_create` 返回 -1，固件立刻拆页（现象是「一开就弹回表盘」）；② `canopus_manager_native.c` 新增 `native_supports()`，没有 `CAP_STYLE` 就不设样式、没有 `CAP_EXTENDED_COMPONENTS` 就把确认框画成普通分节，v9/host 行为不变（host 测试全绿）；③ 新建 screen 上的 label 不继承主题字体，中文是 .notdef 方块，需要 `lvx_font_create("MiSans-Regular", size, 0)`（o66 `0xc355d68`）+ `lv_obj_set_text_font`（`0xc2bce64`，local style prop 90）逐 label 应用。顺带修了 `target_set_hidden` 用错标志位的 bug（原 `0x10` 是 `SCROLLABLE`，`HIDDEN` 是 `0x01`）。版面按真实屏宽（n66 192×490、n67 336×480、o66 212×520，构建脚本传 `-DCANOPUS_MGR_SCREEN_WIDTH`）排成 34 px 单行行、右对齐截断值，一屏 11 行放得下。仍缺：行点击未验证、无滚动（模块多时列表会超出一屏）、n66/n67 未跑到、无真机证据。第二轮（2026-10-25）：launcher 条目现在会进列表——`launcher_load_app_info` 把 app 描述符 +0x3C 字节的 bit1 拷成 launcher 条目的显示位（`entry+16` bit2），`draw_page_with_list` 只画带这一位的条目，`.28` 布局因此设 `hidden_flags = 0x02`；行对象补上 `LV_OBJ_FLAG_CLICKABLE`（bit1，普通 `lv_obj` 默认没有）；页面路由改为延后一拍（`lv_timer_create` 里再 `page_goto`/`page_finish`，因为过渡会同步销毁源页，输入回调里直接换页会在返回后访问已清空的上下文，o66 上表现为整机复位）。模块页（page 1）已确认能画出（直接 `page_goto` 0xCA0001 的截图）。仍未验证：点行触发的换页（正在用 `/data/canopus/diag.txt` 打点确认点击是否到达）、滚动、n66/n67、真机。Mirage 侧修的触摸问题在 `hw/input/hynitron_ts.c`（深睡时丢弃注入事件 → 睡着的手表永远唤不醒），改动尚未提交到 Mirage 仓库。
- o66 `.28` 输入与启用（2026-10-28，仅 emulator 证据，见 `v8-manager-bringup.md` 第 32 轮）：上一轮「触摸到不了 Manager 页面」的结论更正——旧驱动把 n66 的 y 坐标搬到了 o66 的另一种版面上，点的是分节标题。输入链路（`prev_scr`、indev、各层覆盖物）逐项核实无阻断。真正的缺陷是非原地目标同时派发 SHORT_CLICKED 与 CLICKED，确认框被第二次派发取消；v8 后端改为只认 CLICKED。o66 Mirage：Run → 模块 → 详情 → 启用 → 确认，`registry.bin` 0x3c = 1，息屏后同一次开机重开 Manager，重启后模块「运行中」。n66 行为不变，n67 同路径但仍缺 `/system/font`。仍无真机证据，未提升任何能力状态。
- v8 Manager 原生样式与 n67 上屏（2026-10-29，仅 emulator 证据，见 `v8-manager-bringup.md` 第 33 轮）：Band 9 / Band 9 Pro / Band 10 的 Manager 改成系统设置页的版面（大圆角卡片、灰标签加白值的信息块、系统小标题、原生风格确认框）。n67 一直黑屏的两个根因找到并修复：页面描述符布局（`on_resume` 从未被调用）和被指错的 `lv_obj_set_local_style_prop` 记录（它把字体指针低 16 位写成了页面视图的 x）。n67 的完整 3.1.190 资源包从归档的 `ZZ~` 容器解出（`scripts/emu/unpack_zz.py`），`/system/font` 在位后中文正常。n66 首次弹窗的叠影也是同一类问题（3.1.32 页面对象同样是短布局）。三个 v8 目标补了 `opendir/readdir/closedir`，Manager 的「导入手机推送的模块」在 v8 上可用；n67 上 导入 → 启用 → 重启 → 运行中 全链路在 Mirage 通过，n66 导入通过。三台 Supervisor 重新构建 verifier PASS，host 测试与 `generated_stability` 通过；未提升任何能力状态，无真机证据。
- v8 模块自带 UI 页面（2026-10-29，仅 emulator 证据，见 `v8-manager-bringup.md` 第 33 轮补记）：三台上 Manager 详情的「打开界面」都可以打开模块注册的页面（第 4 个 Manager 页面，原生样式）；n66 的「原地详情」绕法已去掉（当年「推第三页黑屏」的根因是页描述符布局，不是 page manager 的层数上限）。顺带修了 v8 刷新缺 `slot` / `has_previous` / `has_ui`、开关行不显示开 / 关；Band 10 / Band 9 Pro 家族的常驻上限提到 184,320 字节。Mirage 上用 `--ui` 测试模块验证了渲染、点击、开关、返回、重进后状态保留（n67、o66），n66 回归通过。三台的启动器图标也已在 Mirage 的应用列表里目视确认并点开（n67 主列表末尾，o66 / n66 在「更多」末尾，须在息屏弹页前打开启动器）。n66 / o66 的 Manager 页描述符设了固件自己的「息屏不回表盘」标志（`flags = 0x0080`），息屏 40 秒后页面仍在且可点（Mirage）；o66 同时改正了长布局的回调偏移（`on_pause / on_destroy / on_ui_destroy` 在 `+0x5c / +0x60 / +0x64`）。n66 的图标在息屏弹栈之后仍在（安装链表里的应用记录不受弹栈影响）；o66 的启动器还看持久顺序表，新增状态中性命令 `PUBLISH_LAUNCHER`（协议 30）由安装器表盘的定时器在应用列表存在时触发，写入图标并 `reset_order_info`，Mirage 上弹栈后图标仍在、点开可用。未提升任何能力状态，无真机证据。
- p65 `.043`（REDMI Watch 6）：**Mirage 端到端跑通，仍是 emulator 证据**（2026-10-25，`EVID-EMU-65043-001/002/003/004`；无真机、无批准，全部记录保持 restricted / PENDING / not_probed）。安装器 Run 五步全部 result 5，cave stage0 → stage1 → stage2 → Supervisor；`/dev/canopus`、`/canopus/install`、`/canopus/registry` 注册成功，Manager 应用出现在 Launcher 并能打开原生页面（系统信息 / target / 固件版本）。模块生命周期已闭环：CPC2 INSTALL → ENABLE(REBOOT_REQUIRED) → RESTORE_AFTER_BOOT 加载，Manager 显示"运行中"；inbox 扫描（opendir/readdir/closedir）把第二个包导入为已禁用槽位。关键修复：`close` 为 `0x1c154d9c`（0x1c154c40 会复位设备）、cave exec 前不编程 MPU（`stage0_mpu = false`）、常驻镜像整段 RW+exec MPU lease、本 VFS 的 `O_RDONLY` 必须为 1、`device_error()` 读满 88 字节 CQD1、消息框按钮 stride 按 5 word。持久化已打通（`EVID-EMU-65043-004`）：`write` 的 VFS 条目更正为 `0x1c159a2c`（分发表 `0xc4a96c4` 的 write 槽；旧 `0x1c158690` 无任何代码引用，每次写都返回 EINVAL），`O_CREAT` 更正为 `4`（`vfs_open 0x1c157d24` 只在 flag bit2 才取 mode 参数）。修正后 Supervisor 自己完成 tmp 创建 → 写入 → rename：CPC2 DISABLE 返回 REBOOT_REQUIRED(8)，QUERY_DEVICE 显示无失败 stage、1 次成功事务，`registry.bin` 当场变化、不留 tmp；安装器表盘不再需要代为发布。
- 新设备体验对齐（2026-11-03，仅 host / emulator 证据，任务清单见 `refactor-plan.md` 同名一节，细节见 `v8-manager-bringup.md` 第 34 轮）：
  - 修好的问题：
    - 模块 loader 的 section 上限；
    - verifier 误拒 `SHF_STRINGS` 段；
    - v8/p65 的模块镜像权限；
    - 88 字节 CQD1；
    - RESTORE 误报 `-6`；
    - 旧 SDK UI entry 被拒（`-22`）。
  - 补上的能力：
    - v8 通知（`EVID-NOTIFY-*-001`）；
    - n67/o66/p65 平台硬件服务；
    - n67/o66 owner pump，熄屏后仍能提交开机稳定性；
    - 第二轮（`v8-manager-bringup.md` 第 35 轮）：n67/o66/p65 的加密 L2 后端（CanopusConnect，`evidence/l2-sram-probe.json`，n67/o66 的 owner pump 并入此文件）、p65 owner pump、n67 电量与充电状态（直接读 PowerManager 全局）。
  - 仍缺：固化（这四台不做；Band 11 的写入器换过之后待真机复测，见下方固化启动一节）、任意时长振动（固件只有预设）、p65 的 Mirage 运行、任何真机证据。
  - 能力状态不变，所有新增记录 restricted / PENDING / not_probed。

## 快应用原生 Feature 服务（2026-11-12，host / 模拟器证据）

- `ctx->quickapp->register_feature`（服务组 15，ADR-CAN-014）：Supervisor 独占 ferry 快应用分发点，每个新快应用在 init 后登记所有已发布的 Feature 描述，
  多个模块不再各自 hook 同一个 vptr。只接受常驻模块，最多 8 个，无注销。
- 只有 `.043`：`FW_QUICKAPP_*` 取自四条 `restricted` / `PENDING` 记录（与字体生命周期绑定方式相同），证据 `EVID-QUICKAPP-1043-001`；记录未提升。
- Mirage `.043` 通过：两个 Feature 在快应用里均可 require，冷启动后随 Supervisor 激活仍能登记，两次独立启动各自 create/require/destroy。无真机。
- astrolink `.043` 已迁到该服务：Mirage 上与 feature_probe 同时激活，同一快应用里 `canopus.astrolink` 与两个探针 Feature 都能 require，
  `getCapabilities()` 返回 `supported true`。`.036` 没有该服务，astrolink 仍自己 hook。

## P65 Resource Hook 与 Corona Manager 接线（2026-10-28，仅静态／指令与 host 证据）

- 使用用户提供的 P65 完整固件与 `best1503_vela.py`，独立恢复 POSIX open `0x0c7357d5`、cache drop `0x0c73baa9`、cache release `0x0c73b99d`；三者保持 `restricted / PENDING / not_probed`，记录为 `STATIC_RECOVERED`。原 cache 候选分别为 socket 与对象属性分配函数，已更正。见 `EVID-RH-P65-CORE-001`。
- 补齐原生 Manager 字体8项绑定及 P65 的 display/layer/draw-unit 偏移，后端使用 P65 默认 allocator/free；`ctx->display` 更正为 `432×514`，内容区宽432、高458。见 `EVID-UI-P65-FONT-LIFECYCLE-001`。新 Supervisor **124,956 B / 174,414 resident**，ELF verifier PASS，stage1/2 **409 / 3,508 B**；生成物检查通过。
- 相邻 Resource Hook 模块默认编入 P65 的图片重定向／定向缓存退休／页面刷新、QuickApp 包名图标、完整系统字体事务、96×96 文件双 bank 日历、四区域背景和模块自有静态模糊。精确 ABI 见 `EVID-FONT-P65-TRANSACTION-001`、`EVID-RH-P65-CALENDAR-001`、`EVID-RH-P65-BACKGROUNDS-001`、`EVID-RH-P65-BLUR-001`；P65 pack revision **3**。删除事件更正为 **35**，绘制背景使用子对象之前的 MAIN_END **24**。缓存 hook 是本固件精确 no-op，未借用 P67 HAL。全部仍为 restricted / PENDING / not_probed。**新 Corona／Supervisor 组合尚未完整 Mirage 验收，无真机或批准，不继承既有 P65 Manager 的 emulator 结论。**

- 2026-11-20（第三次，仅 emulator）：macOS 上用 `Mirage/External/qemu-miwear` 编出 qemu-system-arm 11.1.2（board `p65`），导入 `miwear.watch.p65_v3.100.043_full_662aa7db`，建 Mirage 设备 `canopus-p65`。手机桥得先修 RFCOMM 顺序：固件 SDP 报 `[6, 5]`，6 是小米自有 UUID `0000feea`、5 才是标准 SPP `00001101`，桥按序先开 6 会在认证阶段被固件断链；在 `AstroBox-NG/…/bluetooth/src/emu/session.rs` 对候选通道排序（本地实验补丁，不在本仓库）后改走 5，表盘安装 316,993 B 与 `setWatchface` 均成功。安装器 Run 后设备 `/data/canopus/supervisor.elf` 为 **131,364 B**（新构建），`insert_message uid 0x43414E4F50555310` 之后不再进入 `lvx_notification_start_reminder`，全程 **0 次 `arm_busfault`**；两次开机各跑一次 Run 都如此。同环境下 `-DCANOPUS_NOTIFICATION_START_REMINDER=1u` 的对照版（包 sha `2f172ee8…`）Run 也完成、无 fault，只是 Run 后 guest 一直占着 NSH 控制台（reminder=0 时约 10 秒就释放），因此 **p65 emulator 复现不出真机的 reminder 复位，不能当这个 bug 的回归环境**。以上仅 emulator 证据，不提升任何批准或真机状态；本地日志／截图见 `.local/mirage/p65-notify-2026-11-20/`（不提交）。

- 2026-11-20（第四次，**真机**）：silent 通知修复在设备上成立。`12:47:33` 注入后 `app_launcher_add: /data/canopus/manager_icon.bin` 与 `insert_message uid 0x43414E4F50555310` 之后**没有** `lvx_notification_start_reminder`，没有复位，`install_app_cb: com.canopus.manager` 正常；用户确认「可以注入了」。剩下的问题变成打开管理器：`12:47:49` `[pagemanager] insert_app_to_list pkg = com.canopus.manager` → `on_ui_create: create view 0x3c6c6240:{202, 0}` → `arm_busfault`（`PC 0x003776c6`、`LR 0x0c73d665`、`CFSR 0x8200` = PRECISERR|BFARVALID、`BFAR 0xfffffff3`、`R5 = 0xfffffff3`、`R4 = 0x3d4f8930`）。故障指令是 LVGL RAM 别名区 `sub_3776B0` 的 `LDRB R3,[R5]`，其 `a2` 参数是 `-13`；调用者 `LR` 落在 miwear 容器库 `sub_C73D624`/`sub_C73D404`（`0x0C73xxxx`，与 `P65_LIST_FIRST/NEXT 0x0C73E1C5/E1E5` 同段）。即管理器页在创建阶段把一个 `-13` 当指针传给了 LVGL。PR #3 的 p65 ABI 与当前共享实现的差异（`0x58/0x5c/0x60/0x64` 槽位命名、`LIST_CREATE_TITLE` 的五参数签名警示）是首要嫌疑，尚未确诊。不提升任何批准或真机状态。

- 2026-11-20（第五次，emulator 对照 + 静态闭合）：同一份 `0d085558…`（131,364 B）在 Mirage p65 上打开管理器**不复位**。日志 `insert_app_to_list pkg = com.canopus.manager` → `on_ui_create {202, 0}` 之后全程 0 次 `arm_busfault`，页面画出「系统信息 / 框架 / 管理器 / 固件 3.100.043」。QEMU 对 `LDRB [0xfffffff3]` 不报 BusFault，所以模拟器不能当这次崩溃的回归环境。根因在已安装的 ELF 里对得上：`host_container_create`（`0xfa10`）以 `blx r5` 调用双参数 `lv_obj_create`（`0x00387B79`），**不写 R1**。`host_apply` 在 `node_type == 2`（`CANOPUS_UI_NODE_SECTION`）时留下 `R1 = type - 15 = -13`，正好是真机 `R5/BFAR = 0xfffffff3`。修复：`CANOPUS_MGR_REDMI_WATCH` 下 `lv_obj_create` / image create 显式传 `NULL`（固件默认）。新 Supervisor `92228c87…`，131,380 B，verifier PASS。不提升任何批准或真机状态。

- 2026-11-20（第六次，**真机**）：上述 `NULL` 修复装上之后，用户确认管理器可以打开（「好像能用了」），没有再报复位。仍不提升任何批准状态。

- 2026-11-20（安装器）：Watch 6 的 Run 只 `mkdir /data/canopus`，没有 `/data/canopus/inbox`。模块 `STAGE_BEGIN` 要打开 `/data/canopus/inbox/<id>.upload`，目录不存在就直接 Failed，包体还没开始传。Band 9 / 10 Pro / 11 都会建这个目录。已在 `stage_manager_icon` 末尾补上（父目录刚写过图标）。尚未真机复测，不提升批准状态。

- 2026-11-01 当前组合复跑（仅 emulator，`EVID-EMU-65043-005`；本地截图／日志见 `docs/evidence/p65-rerun-2026-11-01/`，该目录按仓库规则不提交）：Supervisor **126,088 B / 175,134 resident**，Corona 0.3.1 / versionCode 4 **181,224 B / 202,813 resident**，两者 verifier PASS。独立 Mirage P65 上生产安装器 `Run completed`、Manager 中文页面、inbox 导入与启用意图落盘通过；**Corona 立即激活失败，`err -38`**。当前 P65 配置缺少 `CANOPUS_SUP_CLOCK_GETTIME`，Time 服务不暴露，首先被 Corona `bind_context()` 拒绝；另缺模块定时器泵和 Mem 的宏接线。重启后的 Run 恢复也未通过：重试期间出现 REDMI 开机画面，新启动日志含 8 次固件启动横幅，复位根因尚未确定。未跑到 Corona UI 或图片／字体／日历／背景／模糊验收。手机桥默认选 RFCOMM 6 后认证断开，隔离实验优先通道 5 后表盘安装成功；P65 原生加密 L2 后端仍缺失。未修改地址、符号批准或真机状态。

- 2026-11-02 循环复位根因与修复（`EVID-EMU-65043-006`，仅 emulator）：GDB 捕获 Corona 构造器 `0x3d56b98a` 的 `IACCVIOL`；Supervisor MPU `[0x3d540000,0x3d57ffff]` 与模块 RX `[0x3d56ac80,0x3d587f1f]` 重叠。stage2 原先申请 **175,134 B**、映射 **262,144 B**，堆分配器将模块放入未预留的窗口尾部。改为预留完整 lease（额外约 85 KiB），保留模块 RX/RW 权限；两轮独立冷启动都恢复故障前原始启用注册表、Run 后连续触摸 30 轮，启动日志均只有 1 次启动，MPU 回读无重叠，Corona intent 仍为 1。现正常返回缺失服务 `-38`（安装器 `result=6 / error=-20`），没有完成 Corona 功能验收。P65 stage1/2 已重建并更新本地生产资源；旧安装器须重装／更新，只换 Supervisor ELF 不足。本地截图／寄存器证据见 `docs/evidence/p65-reboot-fix-2026-11-02/`。不提升任何批准或真机状态。
- 2026-11-20 首次真机（非 emulator）定位「点 Run 就重启」：设备 `3.100.043` 日志里固定出现 `[launcher] app_launcher_add: /data/canopus/manager_icon.bin` → `notification_manager insert_message uid 0x43414E4F50555310 (+0)` → `lvx_notification_start_reminder` → `notification_use_reminder_toast` → `arm_busfault`（`PC 0x0c80b3e4`、`LR 0c80b3db`、`CFSR 00008200`，`BFAR` 无效）。该序列在同一份日志出现 3 次、寄存器逐位一致，全部对应 `canopus_manager_native_install()` 中 `launcher_add()` 之后紧接着的 `canopus_supervisor_boot_ready()` 通知，故复位来自开机通知而不是 Run 指令本身；之后每次开机重装管理器都会重演。根因沿用 Band 11 crash3（`EVID-NOTIFICATION-4139-002`）模式：p65 走 `CANOPUS_MGR_V8_RECORDS` 的 88 字节记录，普通 `notify()` 从未填 `+0x54` 的 16 字节 focus 上下文（静态的「模块已安装」通知有）。候选修复：Band 11 家族全部通知共用 4 槽清零上下文，p65 同路径。Supervisor **131,416 B / 186,762 resident**，verifier PASS；安装器资源包 316,567 B。真机复测（12:01:15）仍复位，但 PC 前进一条指令（`0x0c80b3e4` → `0x0c80b3e6`）：`+0x54` 非空已让 `LDR R3,[R3]` 通过，真正被解引的是 `R3+4`，所以 +0x54 是另一层对象（手机通知元数据）而非 focus 上下文，该假设不成立。已撤回该改动。
- 2026-11-20（第二次，仅构建／static 证据）：`0x0c80b3e6` 所在 `sub_C80B360` 的调用链只在 `insert_message[0]=0x20` 时出现：`sub_C749CB0`（微信）调 `set_reminder(1)` 后 `root+0x54` 为 `&label`（栈字符串地址，非手机元数据），其余品牌分支传 0；真正让 `+0x54` 非空的只有 `sub_C7DB1C0`（通知列表项复制，`field_0x54 = 源 item`）。故实测路径是 reminder 分发在 `notifications_message_reminder_start` 里拿 `+0x54` 当手机通知解引用，而 p65 本地通知没有手机侧元数据。选择：p65（`CANOPUS_MGR_REDMI_WATCH`）两条通知一律 `start_reminder = 0`，只进通知列表不弹 toast；Band 11 与其他定义集保持 `1`（已真机验证）。Supervisor **131,364 B**，verifier PASS；静态复核：动态路径写入 `[sp,#0x50]=0` 且不写 `[sp,#0x54]`，静态记录 `+0x50/+0x54` 均为 0。**真机侧旁证**：PR #3（`rw6-p65-3.100.043`，用户实机反馈过入口／中文／模块启用可用）的 p65 后端 `manager/target/p65/canopus_p65_notification.h` 把 88 字节记录全部清零后**从不设置 `start_reminder`**，注释写“Start with notification-center delivery, not popup/page callbacks”，其余 callback 字全留 null；该分支只有 Band 11（+88）与 lvgl_v9（+80）后端把 `start_reminder` 置 1。p65 并入共享 `canopus_manager_target.c`（Band 11 header + V8 records）时继承了 `.start_reminder = 1u`，这就是这条故障的来源。可作调试对照的下一跳是复刻 `sub_C749CB0` 的形态（`+0x54 = &label`）。**真机尚未复测**，故障指令链仍为静态推断（`BFAR` 无效），RW6 固件不在仓库。不提升任何批准或真机状态。

## Band 11 `4.100.179` 与全局 safe mode（2026-10-20）

- `.179`（q66tc，build `user-4.100.179-cn-202609302100`）由已审核的 `.155` 包移植：270 条符号记录全部 `restricted` / `PENDING` / `not_probed`，
  没有任何批准、真机证明或能力状态从 `.155` 带过来（`generated_stability.rs` 的 `band11_179_carries_no_approval_from_155` 钉住）。
  当前 280 条记录中有 227 条 `STATIC_RECOVERED`、52 条 `CANDIDATE`、1 条 `FORBIDDEN`。2026-10-24 revision 2 以完整 `.177` / `.179` 函数体和 IDA ABI 复核独立恢复 `lv_obj_area_is_visible` 的精确入口 `0x0c381d4c` / Thumb `0x0c381d4d`；原 `.155` 比较的函数体差异仍保留在来源记录。见 `EVID-RESOURCE-VISIBILITY-4179-001`。仅该入口增加静态恢复证据，全部符号仍为 restricted / PENDING / not_probed，无新增 public veneer、promotion 或设备批准。
- 2026-10-24：`.179` 原生 UI 输入/滚动/图片适配/字体绑定在精确 `.179` IDB 上独立恢复并接线（15 个宏绑定 + 生成器 ABI 常量）：`lv_event_get_indev 0x0c37fc70`、`lv_indev_get_point 0x0c399b90`、`lv_obj_get_scroll_y 0x0c37ff8c`、`native_font_create 0x0c4942e0`、`native_font_release 0x0c915854`、`native_font_wait 0x0c3998a8` 新恢复；`lv_obj_scroll_to_y` / `lv_obj_update_layout` / `lvx_image_set_scale` / `lv_image_decoder_get_info` / 5 个 font_reload 身份沿用已审核 port 记录。事件码、样式属性 ID、对象坐标偏移、display/layer/draw_unit 结构偏移与 font manager 间接全部在 `.179` 反汇编中逐项核实（值与 `.155` 相同但独立成立），证据 `EVID-UI-4179-LAYOUT-INPUT-001` / `EVID-UI-4179-FONT-LIFECYCLE-001`。Supervisor 重新构建 133,068 / 133,120 字节、常驻 183,370 / 184,320，verifier PASS；host 能力位从此覆盖 Corona 需要的 0x39ff6。全部记录仍为 restricted / PENDING / not_probed，**仅 host/static 证据，无真机验证、无能力状态提升**；`.179` 的 `style-card` 与三项输入 gate 自此解除（上文 2026-10-23 的 gate 描述为当时状态）。
- host / emulator 证据：Unicorn 里真实 `.179` 镜像执行 stage1 → stage2 → Supervisor（两种重定位基址）、Manager 注册、原生 UI 指令与通知路径；
  Mirage 里真实 `.179` 固件经生产安装器 Run → 加密 L2 `.canopus` 安装 → SCAN，services 测试 26/27（仅振动跳过）。
- 全局 safe mode：自动进入（连续 3 次未完成的启动、3 次模块隔离而没有一次好启动、注册表不可读）、重启保持、`EXIT_SAFE_MODE`（保持 / 全部停用 / 全部回滚）退出并试运行一次、
  试运行没有稳定就回到 safe mode；Manager 在 safe mode 里提供退出入口。host 测试，未上真机。
- `.043` Supervisor 123,348 / 131,072 字节（2026-10-23 复审修复版构建）；`supervisor_max_size` 已由 114,688 提到 131,072（构建期预算，非常驻 RAM 上限，
  常驻 161,958 / 163,840 未放宽）。

## 原生 UI ABI 2.0 与模块生命周期（2026-10-23）

- 公共 ABI 直接演进到 2.0：`ctx->ui_ext` 并入 `ctx->ui` 并删除，事件改为 `canopus_ui_event_v1`，新增显式能力协商、
  `node_set_visual`、`control`（滚动/位移/捕获）、`post`。**host implemented**，见 ADR-CAN-013。
- 能力按 target 判定，不支持显式返回 `ERR_UNSUPPORTED`；`.043` / `.155` 图片适配（`NATIVE/CONTAIN/COVER/STRETCH`）与任意非零 16-bit 字号（`CANOPUS_UI_CAP_FONT`，按字号缓存 managed wrapper + 原生标签 `DELETE` 绑定 + 渲染队列/VG wait 退役）现已在 host 接入，其它目标仅 `NATIVE` 与 `0/24/28`。
  能力矩阵、生命周期证明、防御性代码消融、五目标预算（`supervisor_max_size` 构建阈值 `131072 -> 133120`，非已证硬件上限，常驻上限未改）、静态证据与双后端四变体回归见 [verification](native-ui-image-font-verification.md)、[font lifecycle ABI](native-ui-font-lifecycle-abi.md)、[ablation](native-ui-defensive-ablation.md)、ADR-CAN-010 / refactor-plan P7.13；只新增 host/static 证据，无新增真机验证或生产批准。
- 模块生命周期走既有 bus（`"canopus/module/state"` + `query_module`），UI 更新经 `ctx->ui->post`，无线程无轮询。
- host 回归（含双后端 ASan/UBSan）、Rust 215 项、生成物检查、五个 active target 构建与 ELF 校验通过。
  隔离 Mirage 中 `.043` / `.155` 完整 Lab 通过（选中第 40 / 46 项并返回恢复），`.179` 支持路径通过，显式 gated 虚拟滚动/指针拖动/捕获。
  证据与构建哈希见 [`evidence/native-ui-abi2-2026-10-23`](evidence/native-ui-abi2-2026-10-23/README.md)。
  2026-10-23 复审 R1–R14（1 high + 13 medium）已修复并重新验收：正式回归进 CI，隔离 Mirage review7 复跑显示/隐藏/重显/到期 Toast 四态、
  标题/重置卡片与超 32 项列表恢复；`.043`/`.179` 因样式属性 ID 未审计 gate `style-card`（`stylefallback` 显式降级），`.179` 另 gate 三项输入能力。
  逐项结果与红绿日志见 [`evidence/native-ui-abi2-review-fixes-2026-10-23`](evidence/native-ui-abi2-review-fixes-2026-10-23/README.md)。
  二次复审回归 N1/N2（多 Toast staged 所有权、CANCEL 销毁后二次删除）已修复并补正式回归（含 ASan/UBSan 与红现场）；staging 所有权/清理按节点类型收口（audit-findings F1–F7）。重新验收见 [`evidence/native-ui-n1n2-fixes-2026-10-23`](evidence/native-ui-n1n2-fixes-2026-10-23/README.md)。
  三次复审 M1（别名 Toast 样式写共享 owner）/L1（尾随隐藏 Toast 压掉可见 Toast）已修复并补正式回归；Toast 驱动规则收口为"最近可见 Toast 驱动、无可见时隐藏"。重新验收见 [`evidence/native-ui-m1l1-fixes-2026-10-23`](evidence/native-ui-m1l1-fixes-2026-10-23/README.md)。
  四次复审 M2（驱动切换不重绘共享 owner 样式）已修复（切换走替换路径全量重绘）并补正式回归；写入面矩阵定稿无残留缺口。重新验收见 [`evidence/native-ui-m2-fixes-2026-10-23`](evidence/native-ui-m2-fixes-2026-10-23/README.md)。
  四次复审 P1/P2（隐藏期样式写残留/隐藏 fresh 节点替换 owner——样式重绘与文本重绘脱钩）按根因修复（不变量：owner 文本被重写 ⇒ 样式同步重绘，隐藏节点不写不替换）、T1（双 header 争 title 改 first-HEADER 驱动）、D1（矩阵补 hidden 触发源）已完成并补正式回归；重新验收见 [`evidence/native-ui-p1p2-fixes-2026-10-23`](evidence/native-ui-p1p2-fixes-2026-10-23/README.md)。能力状态未提升。
- **能力状态未提升**：新增能力仍为 **host implemented**，模拟器只增加 host/emulator 证据；没有新的真机验证或 production approval。

## 固化启动与可见的故障恢复（2026-10-21，host / 模拟器证据）

- **固化启动**（ADR-CAN-012，Band 10 Pro `.043` 与 Band 11 `.155` / `.179`）：默认不固化；AstroBox 的 Canopus 页面确认后，Supervisor 经 `/dev/bes_flash` 把 `rc.sysinit` 的一段等长差异尾段改成
  `sh /data/canopus/b &`，重启后不依赖当前表盘自动加载 Supervisor 并注册 Manager；解除固化写回原内容。Mirage：Band 10 Pro `.043` A 段闪存读写/解除通过；B 段用离线打补丁的 AP 镜像冷启动，
  不手动加载，Supervisor 自己起来，点亮屏幕一次、熄屏后序列走完。亮屏注册 Manager 会使模拟设备复位，所以状态机只在熄屏时推进。**没有真机运行，物理启动验收未做。**
  Band 11：为 `.155` 和 `.179` 实现独立原生引导载荷（`boot.lua` 内嵌 target 原生 loader 及 profile，加载 stage1 → stage2 → supervisor 至 Umem 并发 `START_BOOT`，由熄屏状态机推进完成 Manager 注册并清除 `boot.pending`）；Mirage 冷启动冒烟测试（`scripts/emu/boot_smoke.py 155` / `179`）全通。`.139` 无后台泵，不支持。安装器页面的延时 Auto-run 已删除。
  **2026-11-03 更新：Band 11 真机固化后循环重启**（当时认为闪存被写坏）（`boot-persistence.json` 记 `device: failed`）。同日换了写入器（ADR-CAN-012“写入”）：
  脚本所在的 8 KiB 擦除块里还有在用的只读数据（`.155` 一张驱动 `file_operations` 表，`.043` 分区表与颜色表），而固件 MTD 擦除后会 `usleep(1)` 再编程，
  空隙里读到空表就会崩、复位后块是空的。现在用固件 flash HAL 在同一个 BASEPRI 临界区里擦写整块，先做只清位的探测，按整块 CRC 区分状态，解除固化只清位不擦除，
  读回不对就重试、再写回原脚本，擦除前要求电量 ≥ 30% 或充电，每步记 `/data/canopus/pin.log`。`.043` 用新写入器（Mirage 证据，无真机）；Band 11 只有
  `CANOPUS_BOOT_DEVICE_TEST=1` 的构建打开，等真机复测。新接入的四款设备不做固化。
  同日查到开机路径的第二个问题（ADR-CAN-012“开机脚本里的 `lua`”）：固件的 `lua` 把解释器状态交给屏幕服务（`luaopen_screen` 的三格表）且退出时不收回，
  `boot.lua` 跑完后下一次亮灭屏，miwear 任务就在已释放的状态上跑 Lua，Mirage `.155` 上复位；`b` 每次开机都启动 `lua`，所以会一直重启，很可能就是真机上的循环重启。
  `.043` 也有同样的残留。生成的 `boot.lua` 现在先清掉自己那一格（新符号 `lua.screen_lua_states`，`.043/.155/.179`）。
  另外 2026-11-02 起 Mirage 的触摸模型能在熄屏时唤醒，`boot_smoke.py` 的 Band 11 冷启动改为只点一次。
  **2026-11-08**：用户补充那台是 `.179`、固化提示成功、重启后一直循环、没能救回（售后换机），没有日志。提示成功说明尾段已经写对，`.179` 的块里也没有在用数据，
  更像是 Lua 状态的问题（推断）。Mirage `.179` 用不带归还的 `boot.lua` 复现了循环：300 秒里 `boot.lua` 跑了 6 次（第 1、2、3、1、1、2 次尝试），
  因为走到 Manager 注册的那次开机会清零计数、上限后的开机仍启动 `lua`，原先的 3 次上限拦不住。现在：计数在序列走完一分钟并亮灭一次屏后才清除；
  第 4 次开机 `boot.lua` 删掉 `/data/canopus/b`，之后开机不再运行 `lua`，安装器 Run 写回。Mirage `.043/.155/.179` 冒烟通过（仅 emulator 证据），Band 11 仍默认关闭。
- **故障恢复可见**：Manager 首页写明安全模式原因与“模块仍已安装，本次暂不加载”；被自动停用/回退的模块留在列表里并说明原因；启动后一条通知（安全模式含原因，或哪个模块被自动处理；正常则“Canopus 已加载，管理器可用”）。
  AstroBox 同步显示，且退出安全模式改为先确认。
- **退出安全模式的真实缺陷**：触发阈值的崩溃计数不清零，退出后下次启动立刻又进 safe mode；批量回退逐模块写盘并吞错误。已修，host 测试覆盖真实阈值路径。
- **稳定窗口熄屏也走**：稳定监视同时挂在 owner 后台泵上，熄屏超过 60 s 后启动标记照常清除。
- **体积**：Band 10 的 Supervisor 构建去掉每个函数一条的 `.ARM.exidx` 表（C 模块里无用，连同重定位约 8 KiB），`.043` 现为 109,180 / 114,688 字节（此前 112,304）。`.155` 127,940 / 131,072。

## 平台硬件服务边界（2026-10-18）

- 原先的占位实现已移除：亮度恒 100、息屏状态恒亮、振动忽略时长、电量恒 85、蓝牙恒已连接、唤醒锁无归属、
  `l2_register_rx` 只保存不派发、通知忽略标题。现在每个钩子要么调用 exact-target 的固件入口，要么为空并返回
  `UNSUPPORTED` / 文档化的"未知"值。
- 文件服务补全：绝对路径任意读写，只保护 Canopus 自己的状态（`/data/canopus`、`/dev/canopus`、`/canopus`，不区分大小写、先规整再判断）；
  相对路径落在 `/data/canopus/m.<id>/`（原先的 `m.<id>.<name>` 扁平命名会让 `mod.a`/`b.x` 与 `mod.a.b`/`x` 撞名，已改为每模块一个目录）；
  `mkdir`、`fsync`、`stat`（含 mtime）、`APPEND`/`READ|WRITE`、固件 errno 的如实映射（缺失文件为 `NOTFOUND`）。
- 2026-10-24：FS 组版本 2 追加 `rmdir`（C/Rust），仅删除空目录，非空返回 `NOTEMPTY(-39)`，沿用路径规整与状态目录保护。
  `.043/.139/.155/.179` 的固件入口已静态恢复（`EVID-RMDIR-*`，restricted / PENDING / not_probed）；`.036` 无入口证据，保持 FS 版本 1。
  C host ASan/UBSan、Rust ABI/runtime、五目标服务模块与 Supervisor 构建/verifier、建模 Thumb 适配器测试通过；未做真实文件系统或真机验证，不提升能力状态。
- 系统事件广播（亮灭屏、电量、蓝牙状态）由定时器泵每 500 ms 采样发布，模块无法伪造这三个主题。
- Band 11 `.139/.155` 普通 UI 构建补齐 10 ms LVGL timer pump，入口来自已有精确 target 私有符号，
  沿用现有软件 timer 调度；headless 不支持。LVGL 暂停时不保证后台触发，UI 重建后的自动恢复仍不支持；
  这些 timer 入口保持 `restricted / STATIC_RECOVERED / PENDING / not_probed`，不属于上述新硬件入口的缺失项。
- host implemented：上述服务逻辑与 C host 测试（含 ASan/UBSan）。
- static recovered（`restricted` / `PENDING`，`device: not_probed`）：Band 10 Pro .036/.043 与 Band 11 .139/.155 的 PowerManager、
  MiWearScreen、vibrator、property、`mkdir` 入口，证据 `EVID-PLATFORM-HW-*`。.036/.139 由 .043/.155 的函数体匹配得到。
- 未提升任何能力状态：没有 device verified，也没有 production approved。services 测试已在 Mirage 运行（仅 emulator 证据）：Band 10 Pro `.043` 22/26（4 项显式跳过：timer、振动、screen-on、通知）、Band 11 `.155` 25/26（仅振动跳过，模拟器里没有可达的 vibrator）；.036/.139 没有模拟器运行。
- `get_rssi` 与仅 CPU 的唤醒锁已从 ABI 移除；`is_connected` 改读固件 `system_all_state` 的 MiWear 链路状态（.036/.043/.139/.155）；通知图标改为调用方传入的绝对路径（`post_with_icon` 的 `icon_path`）。

## CanopusConnect（2026-10-18）

- 模块与 AstroBox 插件按模块 id 互发文本/二进制消息（`ctx->connect`，ADR-CAN-009）：CPC2 新增 opcode 19/20/21，走 L2 0x43，
  先于管理器分发处理、不碰管理器状态，发出的事件用独立的 2 槽队列并排在管理器响应之后；`ctx->bt->l2_send` 现在拒绝 0x43。
- host implemented：设备端交付/拒绝/监听按会话失效/与管理器状态隔离（C host 测试，含 ASan/UBSan）；Rust ABI 与 `canopus-runtime::connect`；
  AstroBox core 的线格式与事件、pluginsystem（API Level 4）的 `canopusconnect` 宿主接口与可选的 `on-message` 导出、插件权限提示（zh_CN / en_US）。
- 仅 .043 / .155 提供（需要 L2 后端），其它 target 的 `ctx->connect` 为空。发送队列、`l2_peer` 与 owner 上的发送顺序是 ARM 代码，
  Mirage `.043` / `.155` 的 services 测试已执行 listen/send/remote listening（仅 emulator 证据）；没有 AstroBox 端到端收发，也没有真机运行；未提升任何符号或能力状态。

## 模块注册入口统一（2026-10-18）

- Band 10 Pro 原厂 modlib 的构造函数没有 ctx，只能向 `/dev/canopus` 写 CMR1；Band 11 / portable 的构造函数在 r0 拿到 ctx，走 `ctx->services->module_register`。
  现在两条路只有一个 SDK 入口 `sdk/c/canopus_module_entry.h`（`CANOPUS_MODULE_ENTRY` / `canopus_module_register`），按目标生成配置在编译期选路径；见 ADR-CAN-006 与服务规范 §3。
- 顺带查出并修正：`canopus new` 的 target 模板只有 TODO 桩、`canopus module new` 与 Rust 构造函数 shim、`hello.c` 从来没有注册 descriptor（没有任何 loader 读 `canopus_module_descriptor` 符号）；
  `hello.c`、no-heap-counter 与旧脚手架的 `module_id` 与清单 id 不符，Supervisor 会拒绝注册；Rust 模块此前被限制在 stock-modlib 目标，现在 Band 11 也能构建、通过 verifier，并在 Mirage `.155` 上激活（`canopus new --lang rust` 的模块）。Rust 产物原先带着 debug 段和内嵌 bitcode，其 `.rel.debug_*` 指向未装载的段，Canopus 自己的 ELF loader 判为无效；链接时用 `sdk/rust/c_shim/module.ld` 丢弃它们（51 KB → 12 KB），no-heap-counter 的 `--whole-archive`（2871 个段，超过 loader 的 256 上限）也已去掉，CI 现在用 host loader 检查 Rust 与 C 产物；
  services 测试里仅 Band 10 Pro 才有的原始固件写文件（与 `ctx->fs` 重复）已删。
- Band 11 的 Inline Hook：引擎把 `0x1C…` 指令别名当只读 Flash 一概拒绝，模块自己的代码因此无法 Inline Hook（`.155` services 测试里两项失败，HEAD 上本来就有）。现在平台注册代码视图，经数据视图写入补丁与 trampoline 并做 cache 发布（规范 §2.8）；Unicorn 与 Mirage `.155` 通过，真机 cache 维护未验证。
- CI gate 5 现在对全部 active target 脚手架并构建 Rust、target C 与 portable C 模块。
- 证据级别：host 构建/verifier 与 host 测试；设备侧运行见各 emulator 记录，均不提升能力状态。

## 原生 UI 宿主后端与模块页面（2026-10-18）

- 通用后端 `manager/target/canopus_ui_host.c`（Band 10 Pro / Band 11 共用，ADR-CAN-010）：Manager 自己的三个页面改走它；`ctx->ui_ext`
  让模块登记页面入口，Manager 详情页提供「打开界面」，由 Manager 应用的第 4 个固件页面承载。Manager 的确认框改为语义 `DIALOG`。
- host implemented：入口登记/校验/释放、详情页行与路由、对话框节点顺序（C host 测试，含 ASan/UBSan）；Band 11 固件仿真下 Manager 渲染全部通过。
- Band 10 Pro 的 `supervisor_max_size` 98,304 → 114,688（构建预算，不是实测的固件上限，未在真机验证）。
- Mirage 模拟器端到端（`scripts/emu/ui_pages.py 043|155`，仅 emulator 证据）：真实 AstroBox core 装生产安装器表盘 → Run → 手机装 `ui-demo` →
  触摸走完启动器 > Manager > 模块 > 启用 > 立即激活 > 打开界面 > 页面（开关、点击、第二层、标题返回、退出），`.043` 与 `.155` 均通过
  （断言模块探针序列、运行状态与每步截图）。
- 两个家族的控件、渲染与操作方式对齐：Band 10 Pro 现在也画真正的文本标签（MiSans-Medium）、图片、进度条，隐藏而不是删除不用的行，内容放得下时锁住滚动；
  标题返回在两个家族都先交给模块的 `on_back`；对话框两边都用固件 msgbox（Band 10 Pro mode 2，Band 11 mode 4）。滑块已移除。
  Band 10 Pro 的三处根因：标签缺 CJK 字体样式、`.043` 的 `lv_bar_create` 记录指错、隐藏用错了库入口（`lv_obj_set_hidden` 记录实为 `lv_obj_remove_state`，已在 `.036/.043` 改名并降为 restricted/PENDING，见 ADR-CAN-010）。
- Mirage 控件演示 `ui-gallery`（表单、进度条、文本、图片、对话框、样式、自关页、标题返回）在 `.043` 与 `.155` 上端到端通过（仅 emulator 证据）；
  Band 11 上还修掉单选不显示选中、重绘丢滚动位置、短页面被拖到底、提交失败后页面永久卡死（框架现在回收没完成的树）。
- 新静态证据（restricted / PENDING / not_probed）：`EVID-UI-1036-HOST-001`、`EVID-UI-1043-HOST-001`、`EVID-UI-4139-MSGBOX-001`、`EVID-UI-4155-MSGBOX-001`；
  更正了 `.043` `lv_bar_create` 与 Band 11 `.139/.155` 的 msgbox / object_delete 候选（原先指向别的函数）。
- **真机验证与批准（2026-10-19）**：维护者在 `.043`（Band 10 Pro）与 `.155`（Band 11）真机上运行 UI 宿主，反馈正常，并授权提升为生产可用：
  UI 宿主调用的固件入口（`.043` 28 个、`.155` 30 个）改为 `DEVICE_PROVEN` / `APPROVED`（证据 `EVID-UI-1043-DEVICE-001`、`EVID-UI-4155-DEVICE-001`，清单钉死在 `generated_stability.rs`），
  策略仍是 `restricted`（目标私有，不对模块开放）。UI 宿主在这两个 target 上的能力状态：**device verified / production approved**；证据是维护者反馈，没有设备日志；
  不含 Supervisor 安装路径与注销生命周期，§15 的 CAN-P0-007 等条目未改；`.036/.139` 状态不变。

## 生产就绪整改（2026-10-20，仅 host/emulator 证据）

- **常驻内存**：KV 不再缓存（原 `s_kv` 545 KiB 静态表），Supervisor `.bss` 由 627–647 KB 降到 69–90 KB；`canopus verify --max-resident` 与家族 `supervisor_max_resident`
  是新的构建门槛（`.043` 上限 163,840，`.155` 上限 184,320）。这是构建预算，不是实测的固件上限。
- **崩溃循环防护**：开机启动计数持久化，稳定 60 s 才清零；连续两次未稳定则回退旧代或禁用。global safe mode 自动升级与退出路径已在 K19 实现（见下）。
- **portable 打包**：只给能传服务上下文的 loader（Band 11）生成 portable 产物。
- **模块启动器入口**（ADR-CAN-011）：`ctx->launcher`，两步注册、无注销；Band 11 固件仿真覆盖；CAN-P0-007 仍为 BLOCKED-EVIDENCE。
- ~~Auto-run~~（已被固化启动取代，见下）、**后台 timer**（`.043`/`.155`，time 组版本 2）、**商店清单 `canopus` 兼容元数据**（AstroBox 客户端，本地提交）。
- 以上均无真机运行；`tests/hardware/gates.md` 新增了待验证的设备项。

## Host CLI（2026-10-19）

- `canopus` 命令行体验修整，见 [`cli.md`](cli.md)：仓库与 targets 目录统一定位（任意目录可用，包括装到别处的二进制）、target 版本后缀（`--target 155`）、
  `new` 先校验再创建并带 `--ui` 模板、`package` 拒绝过期 ELF、新增 `clean` / `doctor` / `-v`、可操作的错误信息；`cli/canopus/tests/cli.rs` 3 项集成测试。
  `--ui` 模板在 C 工程里按 5 个 target 的 `-Wall -Wextra -Werror` 编译并过 verifier，但没有在 Mirage 里跑过页面。

## 阶段状态

| Phase | 状态 | 备注 |
|---|---|---|
| 0 项目边界与 schema | READY | 待独立仓库确认（BLK-001） |
| 1 Host CLI 与 target registry | READY（host） | `canopus` CLI：registry/schema/veneer/bindings/verify/package/re |
| 2 C ABI 与 portable runtime | READY（host） | control/lifecycle/resource/diagnostics/module/protocol/supervisor host tests |
| 3 首个 target adapter | READY（host） | xiaomi-band-10-pro-3.101.036 trusted pack、3.101.043 promoted pack、以及 9/9 Pro/11 新生成 static candidate packs、veneer、bindings |
| 4 C module build/package | READY（host） | hello 模块过 verifier；package build/sign/verify 闭环 |
| 5 Device supervisor MVP | HOST-FIXED/DEVICE-PENDING | `/dev/canopus` 注册、v2 transport、生命周期、safe mode host 通过 |
| 6 Native App 与 Launcher adapter | BLOCKED-EVIDENCE | launcher 注册/注销 ABI 需真机证据（CAN-P0-007） |
| 7-12 | 部分 READY（host） | 见 architecture.md §23 与 §15 总表 |

状态语义（来自 `native-manager-ui-plan.md` §15）：

- **OPEN**：不得在 production build 中绕过。
- **BLOCKED-EVIDENCE**：必须先取得 exact-target 证据，不允许猜 ABI。
- **HOST-FIXED/DEVICE-PENDING**：host 完成判据通过，真机 gate 未通过。
- **CLOSED-GATED**：代码修复已存在，仍缺真机 gate。
- **CLOSED**：完成判据全部满足（当前没有任何 P0/P1 标记为 CLOSED）。

## P0/P1 整改（host 侧已关闭，device 待验证）

以下 ID 已在 host 完成修复并测试（写失败测试先行、ASan/UBSan 干净），
状态为 **HOST-FIXED/DEVICE-PENDING**，不代表真机已验证：

- CAN-P0-002 渲染器越界、CAN-P0-003 包归档边界 + INSTALL token、
  CAN-P0-005 removable stop/drain/unload、CAN-P0-006 safe mode policy、
  CAN-P0-008 v2 transport 统一
- CAN-P1-002 pending 状态机、CAN-P1-003 sequence snapshot、
  CAN-P1-004 status writer、CAN-P1-005 event ring、
  CAN-P1-006 store journal/recovery、CAN-P1-007 slot 回收、
  CAN-P1-008 error 语义、CAN-P1-009 ordered-list、
  CAN-P1-010 descriptor 校验、CAN-P1-011 ELF 绝对地址扫描、
  CAN-P1-012 codegen approval gate、CAN-P1-013 资源签名、
  CAN-P1-014 store syscall 正确性

仍 **OPEN / BLOCKED-EVIDENCE**：

- CAN-P0-004 真实 load/unload adapter（stub fail-closed，需 modlib 真机证据）
- CAN-P0-007 launcher/native app ABI 证据（BLOCKED-EVIDENCE）

## 变更日志

| 日期 | 变更 | 证据/备注 |
|---|---|---|
| 2026-08-05 | 建立独立仓库 /Volumes/EXT0/Canopus | AGPL-3.0；CLI 采用 Rust；target id 重命名见 ADR-CAN-001 |
| 2026-10-20 | 生产就绪整改（见上）：KV 流式化与常驻体积门槛、崩溃循环防护、portable 打包、启动器入口、Auto-run、后台 timer、商店清单兼容元数据 | 全量 CI 全绿；host/emulator 证据，无真机 |
| 2026-08-05 | P0/P1 host 整改批次（见上） | 每项一个 commit、测试先行、`./scripts/ci.sh` 全绿 |
| 2026-08-23 | 043 BluetoothAudio Bond `-1107` 第一轮静态纠错 | 撤销错误的 036 16-word/global ABI，恢复 043 stock bts globals 与 17-word descriptor；中间提出的 adapter+120/client+72 布局随后被 `-1113` 真机反馈推翻，不是闭环 |
| 2026-08-23 | 043 BluetoothAudio Bond `-1113` host 修复，device retest pending | exact IDB 证明 adapter+120 是仅 0x24-byte 的 callbacks_list manager，registration handle 才是 `{cookie, descriptor}` 8-byte node；移除 manager+72 越界访问，改为 register mirror → unregister original → 更新 stock handle；新增 `-1114..-1117` 分支诊断与 failure evidence；无真机通过结论 |
| 2026-08-23 | 043 BluetoothAudio `Bond 3/2 0F -1105` 通用 mHDT 修复，device retest pending | 配对已成功但 mHDT rewrite 未命中；删除 target policy bool 与 target-private 重复 packet transform，portable core 从 wire Connection Response 预取 local CID，避免 Configuration 早于 firmware callback 的调度竞态；新增 hook-installed 0x80 / rewrite-hit 0x40 诊断；无真机通过结论 |
| 2026-08-23 | 删除旧 030/9-Pro/11 pack，重提取 9/9-Pro/11 corpus 并生成新 static candidate packs | exact IDB SHA 绑定；036→目标 ensemble 各 123/126；ABI、loader、真机 gate pending |
| 2026-08-23 | 三个新 target 接入 BluetoothAudio 与 LyraPlayer compile-only 构建矩阵 | 6 个 exact-target ELF 均通过 verifier（0 undefined）；candidate facade 无固件 callable、identity gate fail-closed；无真机结论 |
| 2026-08-23 | 按 exact firmware 分离 Band 9/9 Pro NSH mw/exec bootstrap profile | 9175/9132：各自 NSH/VFS/heap/MPU/SRAM cave 静态恢复，两个 exact-target host-check、Lua success/fault smoke、portable ELF loader harness 通过；当前 9175 遗留 Supervisor 被新 verifier 拒绝，9132 尚无重建 Supervisor，release staging 均 fail-closed；无真机结论 |
| 2026-09-08 | 删除低准确度 Band 11 `4.100.108` pack，新建 `xiaomi-band-11-4.100.139`（sha 31ce8225…；exact IDB 35,192 函数、16,127 data objects） | 043→4.100.139 ensemble 匹配 123/124（跨型号，中位 margin 0.0085，仅 14 个 margin≥0.10 记为 STATIC_RECOVERED，其余 CANDIDATE，全部 restricted/PENDING、无 callable wrapper）；idalib 二次核验确认 identity 串（`4.100.139`@0x0CA0D216、`user-4.100.139-cn-202608280000`@0x0CA0D28E）与 4 个锚点/高价值符号（controller_crash_dump、lv_image_set_src、app_install、lvx_page_title_create），并**证伪** register_driver 候选（0xC46C2FE 为 command-311 dispatcher，保持 CANDIDATE）；LVGL v9 确认；loader **BLOCKED**（无 insmod，无 exact Band 11 staged bootstrap，q66 MCU≠Band 9，不得把 Band 9 当成功路线）；SDK generated/private 编译通过、generated stability + fixture + workspace 全绿；BluetoothAudio/LyraPlayer 接入 4.100.139 compile-only env，BluetoothAudio exact-target ELF 过 verifier（27 sections、0 undefined）；无真机结论 |
| 2026-09-08 | Band 11 bootstrap 独立复核与 Lua 执行恢复资源接入 | 原始 Thumb 调用点恢复 register_driver/open/close/read/write/lseek/malloc/free 八项，仍 restricted/PENDING；撤销被误认作 insmod 的 strchr-like 地址；明确 Band 9 inode type=7/private+0x1C 与 Band 11 type=1/private+0x18 不兼容。未完成 custom platform 不再生成候选调用宏。Band 11 main.lua 内嵌 exact-profile pmain 重入恢复，Lua 5.4.0/5.5 真实 C 帧及失败分支测试、资源构建、完整 CI 通过；仅提供命令测试，Supervisor/MPU/cave/Manager 仍 BLOCKED；恢复提前退出会泄漏一份 strdup 路径，未实机验证，见 EVID-BOOTSTRAP-4139-002。 |
| 2026-09-09 | Band 11 完整原生安装器实机测试候选 | 130 symbols 中45项 STATIC_RECOVERED、84项 CANDIDATE、1项 FORBIDDEN；通用 SDK callable 仍为0。独立纠正 app80/page120/launcher28 字节布局及回调偏移；Lua自有长字符串 stage1→Kmem stage2→ELF Supervisor，原子 MPU4–6 租用、保留栈保护7，含缓存行处理与 os.execute 恢复。Run/Clear Env 与 Band9 UI结构一致，根层仅main.lua+5个.bin。真实Lua5.4.0、ARM双重基址/错误回收/设备节点/INSTALL/Manager页面生命周期仿真、ELF verifier和全CI通过；物理设备仍NOT_PROBED，Rust未核验接口仍restricted。 |

## 2026-09-15 Band 11 修复与跨版本适配

- `.139` crash3：已确认通知消费者无条件读取空的 message+92 上下文，PC `0x0c55fe06`、BFAR `0x0d`。改为两份16字节驻留上下文；旧路径精确复现、修复后真实消费者回归通过，真机复测 pending。
- 新增 `.155` 独立 target、C native 生成地址、Rust feature/bindings；139/155 共用 Band 11 prod 目录、统一入口和版本化资源。102 STATIC_RECOVERED / 52 CANDIDATE / 1 FORBIDDEN；继承的拒绝不升级。ARM 启动、Manager 原生列表、通知、Lua编排、ELF verifier 通过；使用本地签名最小ELF验证安装提交与通知（不等于业务模块加载/激活或设备验证）。
- fw-match 增加完整 Thumb 指纹与双向唯一种子，修正相同源函数的别名被错误分配到不同目标地址。139→155 初始种子27,039对，140个名字对应138个函数，10项独立小型oracle命中；不宣称整体准确率或自动ABI批准。

详见 [crash3](../targets/xiaomi-band-11-4.100.139/loader/notification-crash3.md)、[155 target](../targets/xiaomi-band-11-4.100.155/loader/README.md) 与 [matcher说明](../tools/fw-match/README.md)。

2026-09-16：Band 11 框架 prod 合并为一个目录/入口，同时携带 139/155 的四件 native 资源，根层共1个Lua+9个bin。两个版本的真实Lua C帧选择、错误build/重复身份拒绝、ARM启动及通知回归通过。Bluetooth Audio、Lyra Player 增加155 feature/profile，原生页面销毁槽位与Lyra屏幕布局/释放事件分支覆盖155；两模块prod同目录支持139/155，真实155签名产物过verifier、安装通知和ARM模块加载测试。RF/音频/真实显示仍DEVICE-PENDING。

## 2026-12-19 Band 11 `4.100.230` 适配

- 新增 `xiaomi-band-11-4.100.230`（q66cn，OTA 容器 `miwear.watch.q66ys_v4.100.230_full_8935222e.bin`，AP SHA `44388c5a…5f7c`，build `user-4.100.230-cn-202612072300`）：从已审核的 `.179` pack 移植，26,835 个互斥完整函数体锚点，302/305 函数与 24/25 全局命中；反编译对比 264 IDENTICAL / 36 SIMILAR / 2 DIFFERENT（两个 DIFFERENT 全文审阅后接受）。全部记录保持 `restricted / PENDING / not_probed`（270 STATIC_RECOVERED、48 ACCEPTED-CANDIDATE、16 MANUAL-STATIC_RECOVERED、1 MANUAL-CANDIDATE、insmod FORBIDDEN）。
- 关键 ABI 结论：`miwear_transport_l2_rx`（`0xc98e961`）是五参 payload 形态（伪码与 `.179` 逐 token 相同），`.188` 的六参 packet-owner 形态（`RX_PACKET_DATA_OFFSET 0x11`）不适用于本镜像；88 字节 owner timer、Umem heap start `0x3c356b40`、身份串 `0xca0cb76/0xca0cbee` 均独立验证。L2 后端地址见 `evidence/l2-sram-probe.json`，布局审核见 `EVID-UI-4230-LAYOUT-INPUT-001`。
- Host 验证：`canopus target generate --all --check`（12 targets）与全量 `./scripts/ci.sh`（`gate_0`–`gate_8`）通过；`.230` Supervisor 构建 verifier PASS（122,412 B / resident 183,834 / 0 undefined），生产安装器 staging 完成。
- Mirage（q66，`.230`）：原始 OTA 中的 `vela_ap.bin`、模拟器加载的 AP 与 `target.toml` 的 SHA-256 一致。独立实例通过 AstroBox 安装并切换普通 Lua 表盘，212×520 渲染和连续两次点击回调正常。冷启动后唤醒仍显示该表盘，首次点击响应正常。
- **Canopus 端到端已在 Mirage 闭环**。首跑失败于安装器第 6/11 项 `firmware instruction fingerprint mismatch`：根因是 `.230` pack 的 `fingerprint_words` 后 6 项直接复制了 `.188` 的地址——设备 VA 空间满足 file_off = VA − 0x0c0c0000，这些 VA 在 `.230` 镜像里是无关字节。按 `.179` 角色集做 word+context 唯一匹配修正：pair `0xc91dea0/0xc91dea4`、quad `0xc92fb78..88`，与 pack symbol（`mm_memalign 0xc3507e8`、`register_driver 0xc9148c4`、`app_install 0xc6aac98` 的 prologue 词逐个一致）交叉验证，11/11 词在 `.230` 原始 AP 镜像中核实；未弱化任何校验。修正后完整 phone-flow 冒烟通过：安装器加载 Supervisor（`result=0 exec_ok=true`）、加密 CPC2 安装 `hello_portable`（`installed err=0 count=1`，inbox 含 `.cmi/.ko`，`slot0=state:3`）。仅 emulator 证据，真机验证 pending，不提升任何能力状态。
- **system-back 移植**（EVID-UI-4230-SYSTEM-BACK-001，static）：`.230` 的 system-back 处理器在 raw VA `0xc5db4a8`（i64 0xc69b4a8，区间 sha256 `8505f664…f6b7e6`，word 相似度 0.89 vs `.179` 0xc5d9fa8）；descriptor+0x68 回调契约与完成相位 `LDRH [R4,#0xC]; CMP #0x48` 逐字节与 `.179/.155` 相同。`module_page_back_completed_phase()` 加入 `.230`（`manager/target/canopus_manager_target.c`），`test_module_page_back.py` 矩阵覆盖 `.230`（14 项 Unicorn host 测试通过），band11 execute-recovery Lua 测试扩展到 `.230` build。全量 `scripts/ci.sh` 通过。仍无设备证据，不提升状态。

## 2026-12-20 Band 11 `4.100.211` 适配

- 新增 `xiaomi-band-11-4.100.211`（q66，OTA 容器 `miwear.watch.q66nfc_v4.100.211_full_ccb3eabf.bin`，AP SHA `88b17bc5…126b`，build `user-4.100.211-cn-202611301900`）：从已审核的 `.188` pack 移植，26,629 个互斥完整函数体锚点，302/305 函数与 25/25 全局命中；反编译对比 231 IDENTICAL / 61 SIMILAR / 10 DIFFERENT，另对 302 个匹配做了指令级比较（289 个逐条一致，其余 13 个只差字面量池、对齐、寄存器分配或存储顺序，逐个审阅）。全部记录保持 `restricted / PENDING / not_probed`，证据见 `EVID-PORT-4211-001`。
- 自动匹配被人工纠正两处：`app_flash_erase`（ROM thunk 按跳转目标 `0x27A40D` 配对为 `0xc721380`，匹配器的伪码候选跳到另一个 ROM 目标）与 `font_reload_glyph_pending_release`（按类表邻居指针配对为 `0xc38f98c`）。`font_reload_metrics_destroy` 是众多相同空函数之一，保持 CANDIDATE，不导出。
- 关键 ABI 结论：`miwear_transport_l2_rx`（`0xc99f4cd`）与 `.188` 逐指令一致，沿用六参 packet-owner 形态；系统返回处理函数在 `0xc69fa64`（890 字节，回调偏移 `0x68`，完成相位 `0x48` 与 `.188` 相同）；`lv_timer_del` 的删除标志写入经返回值寻址，静态证明链表移除函数返回其第一个参数，与 `.188` 写同一字段。
- 安装器的 11 个固件指令校验字不照抄 `.188` 地址，逐项经所在函数换算后在 `.211` 原始镜像读出核对。
- Host 验证：`canopus target generate --all --check`（13 targets）与全量 `./scripts/ci.sh`（`gate_0`–`gate_8`）通过；`.211` Supervisor 构建 verifier PASS（183,818 B resident / 0 undefined）；14 项 module-page-back 模拟测试覆盖 `.211`。
- **未验证**：没有 Mirage 运行，没有真机。上述均为静态与主机证据。

## 2026-11-30 Band 10 `3.1.33` 与 Band 11 `4.100.188` 适配

- 新增 `xiaomi-band-10-3.1.33`（o66，SHA `f8d5e314…9df7`）：从 `xiaomi-band-10-3.1.28` 移植并对照 `3.1.33` 固件核对（`EVID-O66-3133-PORT-001`、`EVID-O66-3133-RUNTIME-001`），生成 C/Rust target 绑定；全部记录保持 `restricted / PENDING / not_probed`。
- 更新 `xiaomi-band-10-3.1.28`：补充 launcher / UI 精确符号与静态证据；Band 10 安装器入口（`watchfaces/canopus-installer-prod/xiaomi-band-10/`、`scripts/build_o66_installer.py`）改为读取 `ro.build.version` 选择 `3.1.28` / `3.1.33` 目标资源。
- 新增 `xiaomi-band-11-4.100.188`（q66cn，SHA `d8c517e3…e325`）：新增 target、符号、生成 C/Rust 绑定与 staged loader profile；全部记录保持 `restricted / PENDING / not_probed`。
- 验证：`canopus target generate --all --check`（11 targets）与全量 `./scripts/ci.sh`（`gate_0`–`gate_8`）通过；Mirage 模拟器上完成 `3.1.33` 与 `4.100.188` 安装器加载及第三方模块安装（仅 host / emulator 证据，真机验证仍 pending）。

## 2026-12-03 n67 安装器 Run 重启修复与 v8 安装流程

- 设备日志 `device-n67-20261203-021235-19330_log.tar.gz` 两次记录相同 BusFault：PC `0x0c240760`、BFAR `0x8`，调用来自 `reset_order_info(0)`。精确 3.1.190 固件回放与实际 ARM Manager 注册路径均复现此故障。
- n67 使用原生应用列表维护路径时不再追加旧的无参数 UI 重排调用；图标对象检查使用 n67 的 `item+16`，`item+12` 保留为图标资源指针。n67 排序记录按原厂 128 字节包名 + 1 字节标志维护，o66 保持原有 app id 记录和 `item+12` 对象布局。
- n67/o66 安装器共用 `common/flow.lua`，嵌入 Band11 的 UI timer/coroutine 进度运行器：恢复已启用模块、注册管理器、注册模块应用、发布应用列表入口。完成后显示从应用列表打开管理器的提示，不自动切页；保留 Run / Clear Env。
- n67 按 o66 使用纵向列布局与 28px 间距，保留各自宽度和按钮字号。清理需要二次确认，页面销毁取消待执行任务。
- 已通过 n67 精确固件崩溃回归、o66 启动器/精确 .28 页面生命周期回归、Lua 成功/失败/取消/清理/双固件选择与 loader 配置检查，共 16 项 Python 测试（Lua 子场景 10 项）；n67 .190、o66 .28/.33 Supervisor 构建与 verifier 均通过。以上为 host/emulator 证据，尚不替代本次修复的真机复测，不提升符号或设备批准状态。
- Mirage 现有实例 `band9pro-190-test` 与 `canopus-contrib-band10-33` 已写入完整 resource.bin 与解包资源并逐字节回读校验。冷启动后唤醒屏幕，重新点击 Run，确认新进度页与完成页；同时读回 Run 写入的 Supervisor 并与最终包逐字节比较，n67 为 130448 字节、SHA `b52fd55c…97b8f`，o66 .33 为 130288 字节、SHA `1eadcfa6…6f67`。旧休眠缓存截图不作为运行证据。截图为 NeoMusic_For_Band 下 `.local/mirage/screenshots/{n67,o66}-final-{ready,progress,completed}.png`；包清单和读回验证分别保存在 `build/installer-flow-20261203/final-packages.json`、`simulator-run-verification.json`。


## 2026-12-03 n67 内存、原生列表与 NeoMusic 跟进

- 后续日志 `device-n67-20261203-030119-19330_log.tar.gz` 报告入口缺失、Run 无法重新打开管理器和熄屏后无显示。精确启动代码确认旧 `0x20080000` cave 落在固件初始化 RAM `0x200765c0..0x2008124c` 中；旧 stage0/result/stage1 会覆盖该区。已删除 n67 cave profile，改用现有 Lua-owned stage1/stage2。n67 heap start/end 偏移为 `0x14/0x18`、mallinfo 六字、UMem 上界 `0x3e000000`；默认 o66 ABI 不变。见 `EVID-STATIC-9190-BOOT-MEMORY-001`。尚未锁定真机显示失效的具体被覆盖表项，不能把模拟器结果当作真机修复结论。
- 安装完成后的 Run 发送 OPEN_MANAGER；n67 发布入口也不再调用 `reset_order_info(0)`。NeoMusic n67 图标按 LVGL v8 四字节 CF5 header 写入；其他 target 保留原格式。此前 Mirage 管理器与 NeoMusic 各三次自动熄屏/触摸唤醒检查通过，报告位于 NeoMusic_For_Band 的 `build/n67-030119-fix/`。n67 没有物理 Home 键，唤醒使用触摸。
- 原生模块列表 body 曾硬编码 `212×452`、顶部 68，而 NeoMusic 在行布局完成后再把 n67 body 改为 `336×414`。现由宿主按 family 的屏幕尺寸和顶部 66 在创建时布局，移除模块侧的事后尺寸修补。新增真实 ARM v8 backend 回归，检查首次 body/row 几何。
- n67 缺少 `lv_obj_get_scroll_y`，已有的 o66 同页行起点补偿和分路由滚动保存/恢复因此未参与编译。补充精确 `0x0c23bd02` 函数及 `EVID-STATIC-9190-SCROLL-Y-001`，重新生成 C/Rust 绑定。实际固件 getter 的空值、正/负滚动返回 ABI 与 n67/o66 .33 同页刷新、切页返回回归通过。
- NeoMusic 歌词背景复用了稳定图像描述符，离屏页面在 detach 后仍可能被固件绘制并留下旧纹理缓存。恢复绑定背景时同时清理 incoming 图像缓存；真实模块页面 pause/resume、异页换图、后台生成、歌词恢复回归先失败后通过（ASan/UBSan）。v8 的图像转换仍由原有 prepare/free 清理转换描述符。
- 本次 n67 Supervisor 130628 B / resident 180342 B，SHA `6c40303b…833b0`；o66 .33 130380 B / resident 180142 B，SHA `208065ec…34b4f`，均 verifier PASS、0 undefined。Canopus host suite、generated_stability 20 项、列表 ARM 回归及精确 o66 .28 页面生命周期/Lua 流程通过。NeoMusic 六个 exact target 的版本 65 均构建、verifier 和 package verify 通过；每设备包保留同设备多固件 target。
- 符号仍为 restricted / PENDING / not_probed；以上是 host/emulator 证据，未提升 device verified / production approved。

- Mirage 实图补验：现有 n67 `band9pro-190-test` 的 NeoMusic「联系我们」首次进入、返回后再次进入均完整对齐。截图 `n67-native-list-first-enter-fixed.png`、`n67-native-list-reenter-fixed.png` 位于 NeoMusic_For_Band `.local/mirage/screenshots/`。
- 歌词背景在已有授权的 `band11-188-neomusic` 上复测：导入 pending.zip 全部 21 首/63 个资产，逐一回读，并以真实 Rust catalog decoder 校验 NML3 索引。流程「歌曲 1 歌词 → 播放器切至歌曲 2 → 歌词」直接呈现歌曲 2 的背景；与再次进入该歌曲歌词页的背景区域逐像素相同。报告 `build/n67-list-lyrics-fix/band11/lyrics-background-test.json` 为 PASS。只验证页面切歌与背景更新，不将未配对耳机情况下的界面切歌计作音频播放验证。

- n67 底部动作实测：临时无音频、无授权逻辑的 `list_probe` 仅调用宿主语义列表接口。长列表首次进入、二级页首次进入均对齐；父页底部连续点击三次计数 0→3，子页底部再点击一次至 4，点击前后可见行区域逐像素相同；返回父页恢复原滚动位置且可见行逐像素相同。报告 `build/n67-list-lyrics-fix/n67-scroll-actions.json` 为 PASS；截图 `n67-probe-*.png`。夹具源码与包仅存 ignored build 目录，测试后从模拟器移除，未添加到产品或分发包。

### 2026-12-03：n67 返回标识与安装器清理补验

- v8 宿主在模块语义页中按 `NAVIGATION_HEADER.show_back` 选用 n67 原厂标题组件的模式 0/1；真实返回图标及标题点击均按当前语义事件绑定派发，隐藏的旧标题不能触发旧事件，标题对象在两种模式之间复用。ARM 回归覆盖模式切换、旧事件隔离及列表几何/滚动。
- 安装器清理命令统一为 `rm -r /data/canopus`，保留 Run / Clear Env 的英文按钮及两次确认。原 n67 Mirage 实际确认后显示「环境已清理」，关闭模拟器后离线确认 `/canopus` 目录确已删除；随后恢复最终宿主与 NeoMusic 65 并逐字节回读模块和 receipt。
- 原生模块列表和详情页已观察到系统返回图标。此条仅记录 host/emulator 验证，不提升能力状态；本轮不合并远端。


## 2026-12-03 · n67 修复与上游界面对齐

- 隔离整合基线 `66b957bb`，保留 Lua-owned n67 加载器及其堆 ABI、模块启动器发布、原生返回标题、列表宽度与滚动恢复；不提升能力状态。
- 安装器使用上游共用 `installer_ui.lua` 与进度运行器，n67/o66 保留各自的精确加载链，清理命令统一为 `rm -r`。旧 `common/flow.lua` 与 n67 重复模板已撤除。
- n67 固件无 NSH `getprop`，继续由精确 profile 与指令指纹核验目标。
- owned loader 家族沿用现有可重定位 ELF 元数据裁剪；Pro 使用 `-Oz` 保持原驻留预算。n67 宿主 106652 B / 177078 resident；Pro .043 为 117280 B / 166404 resident。
- 完整 CI gate_0..gate_8 通过；77 项 Python 回归通过（20 项因缺少相应固件/显式设备探针条件跳过），n67 三项真实 ARM loader/launcher 回归通过。
- 2026-12-04：原 n67 `band9pro-190-test` 已部署整合宿主，安装器、Manager、正常授权 NeoMusic 65 与全部 21 首缓存歌曲实际运行。19 文件逐字节读回一致；真实 A2DP 6926 包/18023 SBC 帧可解码，马达 RTP 增加 225280 个有效样本、暂停停止增长，切回蓝牙后熄屏继续实播且可触摸唤醒。原生标题四级连续返回及完整长许可证滚动通过。
- 截图统一右偏来自 Mirage n67 面板缺少 `panel_x_offset=12`（原厂 CASET 12..347），只修正仿真板级映射；应用横向补偿已撤销。真实设备用户确认无偏移。
- 证据位于 NeoMusic_For_Band `build/n67-current-fix/` 的部署、音频、UI、熄屏/唤醒报告和实图。本节仅 host/emulator 证据，不提升 device verified / production approved；真实机械、射频与稳定性仍由实机验收。


### 2026-12-04：n67 / o66 Manager 模态层级与上游整合

在隔离工作树 `build/upstream-n67-fixes` 上以 upstream `3403dd2d` 为基线保留原 n67、Band10 3.1.28/3.1.33 和 Band11 4.100.188 修复。

v8 Manager 复用确认遮罩前，以真实 `lv_obj_move_to_index(overlay, -1)` 调整兄弟节点顺序，阻止模态期间底层操作行分发事件。首次弹窗之后新建“立即激活/禁用”等行不再覆盖旧遮罩。调用仅用于已有模块 UI 能力的 n67/o66 后端，未扩大其它 target 的行为。

本次真实模拟器测试暴露了历史移植的 `lv_obj_move_to_index` 错误入口；纠正为 n67 `.190` `0x0c240ed0`、o66 `.28` `0x0c2bced4`、o66 `.33` `0x0c26cf34`。分别新增静态 evidence 并重新生成 C veneer 与 Rust 绑定；**保持 restricted / STATIC_RECOVERED / PENDING**。`test_v8_modal_firmware.py` 使用三份精确哈希固件执行真实重排指令，模型仅接管 CHILD_CHANGED 与重绘通知，覆盖负索引、前移、后移、越界及兄弟节点完整性。`test_v8_module_list.py` 覆盖新增行后重复弹窗的层级。

10 Pro/Band11 的 v9 原生 message box 使用不同生命周期；新增宿主回归确认普通行重建后重新创建弹窗，未发现相同的复用层级问题。模拟器与 host 测试不提升真机能力状态。


### 2026-12-05 · Manager 独立分类与模块原生根入口

v8 Manager 自身安装即注册原生应用分类，消除空模块时入页动画被 QuickApp 分支跳过的问题；新增 `.28` 三项精确符号保持 restricted / STATIC_RECOVERED / PENDING / not_probed。精确固件指令、三台既有 Mirage 的逐帧动画和87项 Python/ARM gate 验证通过（19项条件跳过）。Band11 Manager 使用模块已注册根页，`.188` 采用已静态恢复的 `0x48` 返回完成阶段；生命周期回归和 `.179/.188` 模拟器导航通过。详细进度见 `refactor-plan.md` 2026-12-05节；不提升 device verified / production approved。
