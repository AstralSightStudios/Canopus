/*
 * canopus_i18n.c — static zero-allocation UI string table for Canopus Manager.
 *
 * Strings are packed into one NUL-separated pool per language so the ELF
 * carries 4 base pointers instead of 4 * CANOPUS_STR_COUNT relocated pointers.
 */
#include "canopus_i18n.h"

#define LANG_EN 0u
#define LANG_ZH 1u
#define LANG_TW 2u
#define LANG_JA 3u
#define LANG_COUNT 4u

#define CANOPUS_I18N_DEVICE_LIST(X) \
    /* States */ \
    X(CANOPUS_STR_STATE_DISCOVERED, "Discovered", "已发现", "已發現", "検出済み") \
    X(CANOPUS_STR_STATE_VERIFIED, "Verified", "已验证", "已驗證", "検証済み") \
    X(CANOPUS_STR_STATE_INSTALLED, "Installed", "已安装", "已安裝", "導入済み") \
    X(CANOPUS_STR_STATE_DISABLED, "Disabled", "已禁用", "已停用", "無効") \
    X(CANOPUS_STR_STATE_ENABLED, "Enabled", "已启用", "已啟用", "有効") \
    X(CANOPUS_STR_STATE_LOADING, "Loading", "加载中", "載入中", "読込中") \
    X(CANOPUS_STR_STATE_PREPARING, "Preparing", "准备中", "準備中", "準備中") \
    X(CANOPUS_STR_STATE_READY, "Ready", "就绪", "就緒", "準備完了") \
    X(CANOPUS_STR_STATE_ACTIVE, "Active", "运行中", "運行中", "実行中") \
    X(CANOPUS_STR_STATE_STOPPING, "Stopping", "停止中", "停止中", "停止中") \
    X(CANOPUS_STR_STATE_DRAINING, "Draining", "排空中", "排空中", "終了待機") \
    X(CANOPUS_STR_STATE_UNLOADED, "Unloaded", "已卸载", "已卸載", "解除済み") \
    X(CANOPUS_STR_STATE_BOOT_RESIDENT, "Boot resident", "启动时常驻", "開機常駐", "起動時常駐") \
    X(CANOPUS_STR_STATE_DISABLED_NEXT_BOOT, "Disabled next boot", "下次启动时禁用", "下次開機停用", "次回起動時無効") \
    X(CANOPUS_STR_STATE_FAILED, "Failed", "运行失败", "運行失敗", "実行失敗") \
    X(CANOPUS_STR_STATE_FAIL_STOP, "Fail-stop", "故障停止", "故障停止", "異常停止") \
    X(CANOPUS_STR_STATE_QUARANTINED_NEXT_BOOT, "Quarantined next boot", "下次启动时隔离", "下次開機隔離", "次回起動時隔離") \
    X(CANOPUS_STR_STATE_UPDATE_STAGED, "Update staged", "更新已暂存", "更新已暫存", "更新準備済み") \
    X(CANOPUS_STR_STATE_REBOOT_REQUIRED, "Reboot required", "需要重启", "需要重啟", "再起動が必要") \
    X(CANOPUS_STR_STATE_REMOVE_PENDING, "Remove pending", "等待移除", "等待移除", "削除待ち") \
    /* Lifecycle classes */ \
    X(CANOPUS_STR_LIFE_REMOVABLE, "Removable", "可移除", "可移除", "削除可能") \
    X(CANOPUS_STR_LIFE_RESIDENT_AFTER_ACT, "Resident after activation", "激活后常驻", "啟動後常駐", "起動後常駐") \
    X(CANOPUS_STR_LIFE_ALWAYS_RESIDENT, "Always resident", "始终常驻", "始終常駐", "常時常駐") \
    X(CANOPUS_STR_LIFE_PATCH_REBOOT, "Patch / reboot required", "需补丁/重启", "需修補/重啟", "パッチ/再起動") \
    /* Overview / framework / error formatting */ \
    X(CANOPUS_STR_OVERVIEW_INSTALLED_SEP, " installed / ", " 已装 / ", " 已裝 / ", " 導入 / ") \
    X(CANOPUS_STR_OVERVIEW_RUNNING_SUFFIX, " active", " 运行", " 運行", " 実行中") \
    X(CANOPUS_STR_FRAMEWORK_PREFIX, "v1 / rev ", "版本 1 / 修订号 ", "版本 1 / 修訂號 ", "v1 / rev ") \
    X(CANOPUS_STR_ERR_GENERIC, "Error", "错误", "錯誤", "エラー") \
    X(CANOPUS_STR_ERR_STAGE, "Stage failed", "暂存失败", "暫存失敗", "準備失敗") \
    X(CANOPUS_STR_ERR_LOAD, "Load failed", "加载失败", "載入失敗", "読込失敗") \
    X(CANOPUS_STR_ERR_REG_CORRUPT, "Registry corrupt", "注册表损坏", "註冊表損壞", "レジストリ破損") \
    X(CANOPUS_STR_ERR_REG, "Registry error", "注册表错误", "註冊表錯誤", "レジストリ異常") \
    X(CANOPUS_STR_ERR_BAD_DESC, "Invalid descriptor", "描述无效", "描述無效", "記述子が無効") \
    X(CANOPUS_STR_ERR_ACTIVATE, "Activate failed", "激活失败", "啟動失敗", "起動失敗") \
    X(CANOPUS_STR_ERR_UNSUPPORTED, "Unsupported", "服务不支持", "服務不支援", "非対応") \
    /* Persistence stages */ \
    X(CANOPUS_STR_PERSIST_READY, "Ready", "就绪", "就緒", "準備完了") \
    X(CANOPUS_STR_PERSIST_OPEN_TMP, "Open temp file", "打开临时文件", "開啟暫存檔", "一時ファイル開く") \
    X(CANOPUS_STR_PERSIST_WRITE_TMP, "Write temp file", "写入临时文件", "寫入暫存檔", "一時ファイル書込") \
    X(CANOPUS_STR_PERSIST_CLOSE_TMP, "Close temp file", "关闭临时文件", "關閉暫存檔", "一時ファイル閉鎖") \
    X(CANOPUS_STR_PERSIST_VERIFY_TMP, "Verify temp file", "验证临时文件", "驗證暫存檔", "一時ファイル検証") \
    X(CANOPUS_STR_PERSIST_RENAME, "Rename registry", "重命名注册表", "重新命名註冊表", "レジストリ更新") \
    X(CANOPUS_STR_PERSIST_VERIFY_FINAL, "Verify final registry", "验证最终注册表", "驗證最終註冊表", "最終レジストリ検証") \
    X(CANOPUS_STR_PERSIST_RESTORE_OPEN, "Open registry at boot", "启动时打开注册表", "開機開啟註冊表", "起動時レジストリ開") \
    X(CANOPUS_STR_PERSIST_RESTORE_READ, "Read registry at boot", "启动时读取注册表", "開機讀取註冊表", "起動時レジストリ読") \
    /* Operation results */ \
    X(CANOPUS_STR_RES_UNKNOWN, "Unknown result", "未知结果", "未知結果", "不明な結果") \
    X(CANOPUS_STR_RES_REJECTED, "Rejected", "操作被拒绝", "操作被拒絕", "拒否されました") \
    X(CANOPUS_STR_RES_FAILED, "Failed", "操作失败", "操作失敗", "失敗しました") \
    X(CANOPUS_STR_RES_DISALLOWED, "Disallowed", "操作未允许", "操作未允許", "許可されていません") \
    X(CANOPUS_STR_RES_CODE_PREFIX, " (code ", " (状态码 ", " (狀態碼 ", " (コード ") \
    /* Safe mode reasons */ \
    X(CANOPUS_STR_SAFE_USER, "Entered by user", "用户主动进入", "使用者主動進入", "手動で移行") \
    X(CANOPUS_STR_SAFE_BOOT_FAIL, "Repeated boot failures", "模块连续启动失败", "模組連續啟動失敗", "起動連続失敗") \
    X(CANOPUS_STR_SAFE_INCOMPLETE, "Previous boot incomplete", "上次启动未完成", "上次啟動未完成", "前回起動未完了") \
    X(CANOPUS_STR_SAFE_REG_CORRUPT, "Registry corrupted", "模块注册表损坏", "模組註冊表損壞", "レジストリ破損") \
    X(CANOPUS_STR_SAFE_PROTO_MISMATCH, "Framework mismatch", "框架协议不匹配", "框架協議不相符", "フレームワーク不一致") \
    X(CANOPUS_STR_SAFE_UNKNOWN, "Unknown reason", "原因未知", "原因未知", "原因不明") \
    /* Module detail phrases */ \
    X(CANOPUS_STR_MOD_SAFE_SKIP, "Safe mode (skipped)", "安全模式，暂不加载", "安全模式，暫不載入", "セーフモード(スキップ)") \
    X(CANOPUS_STR_MOD_CRASH_DISABLED, "Disabled (crash loop)", "因连续启动失败已停用", "因連續啟動失敗已停用", "連続失敗により無効化") \
    X(CANOPUS_STR_MOD_ROLLBACK_PREFIX, "Rolled back to v", "已自动回退到版本 ", "已自動還原到版本 ", "ロールバック先 v") \
    X(CANOPUS_STR_MOD_VERSION_SEP, " / v", " / 版本 ", " / 版本 ", " / v") \
    /* Device / alert / actions */ \
    X(CANOPUS_STR_SEC_SAFE_MODE, "Safe Mode", "安全模式", "安全模式", "セーフモード") \
    X(CANOPUS_STR_LBL_REASON, "Reason", "原因", "原因", "理由") \
    X(CANOPUS_STR_TXT_SAFE_EXPLANATION, "Modules remain installed but are not loaded.", "模块仍已安装，本次暂不加载。", "模組仍已安裝，本次暫不載入。", "モジュールは未読込のまま保持されます。") \
    X(CANOPUS_STR_ACT_EXIT_SAFE_KEEP, "Exit Safe Mode", "退出安全模式", "退出安全模式", "セーフモード終了") \
    X(CANOPUS_STR_DET_REBOOT_RESUME, "Resume after reboot", "重启后恢复运行", "重啟後恢復運行", "再起動後に再開") \
    X(CANOPUS_STR_ACT_EXIT_SAFE_DISABLE, "Exit & Disable All", "退出并停用全部模块", "退出並停用全部模組", "終了して全無効化") \
    X(CANOPUS_STR_SEC_ALERT, "Alerts", "异常提示", "異常提示", "警告") \
    X(CANOPUS_STR_LBL_SYS_ERROR, "System Error", "系统错误", "系統錯誤", "システムエラー") \
    X(CANOPUS_STR_LBL_LAST_OP, "Last Op", "上次操作", "上次操作", "前回の操作") \
    X(CANOPUS_STR_LBL_MOD_QUERY, "Module Query", "模块查询", "模組查詢", "モジュール照会") \
    X(CANOPUS_STR_SLOT_PREFIX, "Slot ", "槽位 ", "槽位 ", "スロット ") \
    X(CANOPUS_STR_SLOT_READ_FAIL_SEP, " read failed (", " 读取失败 (", " 讀取失敗 (", " 読取失敗 (") \
    X(CANOPUS_STR_SEC_MANAGE, "Manage", "管理", "管理", "管理") \
    X(CANOPUS_STR_ACT_MODULES, "Modules", "模块", "模組", "モジュール") \
    X(CANOPUS_STR_ACT_INSTALL_PKG, "Install Package", "安装软件包", "安裝軟體套件", "パッケージ導入") \
    X(CANOPUS_STR_ACT_DEVICE_INFO, "Device Info", "设备信息", "裝置資訊", "デバイス情報") \
    /* Device info page */ \
    X(CANOPUS_STR_LBL_TARGET, "Target", "目标设备", "目標裝置", "ターゲット") \
    X(CANOPUS_STR_LBL_FIRMWARE, "Firmware", "固件", "韌體", "ファームウェア") \
    X(CANOPUS_STR_LBL_BUILD, "Build", "构建", "建置", "ビルド") \
    X(CANOPUS_STR_LBL_FRAMEWORK, "Framework", "框架", "框架", "フレームワーク") \
    X(CANOPUS_STR_LBL_MANAGER, "Manager", "管理器", "管理器", "マネージャー") \
    X(CANOPUS_STR_VAL_NATIVE_ABI, "Native UI ABI 2.0", "原生 UI ABI 2.0", "原生 UI ABI 2.0", "Native UI ABI 2.0") \
    X(CANOPUS_STR_LBL_REGISTRY, "Registry", "注册表", "註冊表", "レジストリ") \
    X(CANOPUS_STR_LBL_FS_ERRNO, "FS Errno", "文件系统错误号", "檔案系統錯誤碼", "FS エラー番号") \
    X(CANOPUS_STR_LBL_VERIFIED_SAVES, "Verified Saves", "已验证保存次数", "已驗證儲存次數", "検証済み保存回数") \
    /* Module list / detail */ \
    X(CANOPUS_STR_TXT_NO_MODULES, "No modules installed", "暂无已安装模块", "暫無已安裝模組", "導入済みモジュールなし") \
    X(CANOPUS_STR_TXT_UNNAMED_MODULE, "Unnamed module", "未命名模块", "未命名模組", "名称未設定モジュール") \
    X(CANOPUS_STR_LBL_STATE, "State", "状态", "狀態", "状態") \
    X(CANOPUS_STR_LBL_LIFECYCLE, "Lifecycle", "生命周期", "生命週期", "ライフサイクル") \
    X(CANOPUS_STR_LBL_MODULE_ERROR, "Module Error", "模块错误", "模組錯誤", "モジュールエラー") \
    X(CANOPUS_STR_ACT_OPEN_UI, "Open UI", "打开界面", "開啟介面", "UI を開く") \
    X(CANOPUS_STR_ACT_ACTIVATE, "Activate Now", "立即激活", "立即啟用", "今すぐ起動") \
    X(CANOPUS_STR_ACT_ENABLE, "Enable", "启用", "啟用", "有効化") \
    X(CANOPUS_STR_DET_REBOOT_EFFECTIVE, "Effective after reboot", "重启后生效", "重啟後生效", "再起動後に有効") \
    X(CANOPUS_STR_DET_BOOT_AUTOLOAD, "Load automatically at boot", "开机自动加载", "開機自動載入", "起動時に自動読込") \
    X(CANOPUS_STR_ACT_ROLLBACK, "Rollback", "回滚", "還原", "ロールバック") \
    X(CANOPUS_STR_DET_REBOOT_ROLLBACK, "Restore previous on reboot", "重启后恢复上一版本", "重啟後還原上一版本", "再起動後に前版復元") \
    X(CANOPUS_STR_ACT_DISABLE, "Disable", "禁用", "停用", "無効化") \
    X(CANOPUS_STR_DET_REBOOT_DISABLE, "Disable after reboot", "重启后停用", "重啟後停用", "再起動後に無効") \
    X(CANOPUS_STR_ACT_REMOVE, "Remove", "移除", "移除", "削除") \
    /* Confirmations */ \
    X(CANOPUS_STR_MSG_ACTIVATE, "Run module now? Resident modules need a reboot to stop.", "立即运行模块？常驻模块需重启才能停用。", "立即執行模組？常駐模組需重啟才能停用。", "今すぐ実行しますか？常駐版は再起動で停止します。") \
    X(CANOPUS_STR_MSG_INSTALL, "Install staged module package?", "安装已暂存的模块包？", "安裝已暫存的模組套件？", "準備済みパッケージを導入しますか？") \
    X(CANOPUS_STR_MSG_ENABLE, "Enable this module on next reboot?", "下次重启时启用该模块？", "下次重啟時啟用該模組？", "次回再起動時に有効化しますか？") \
    X(CANOPUS_STR_MSG_DISABLE, "Disable this module after reboot?", "重启后停用该模块？", "重啟後停用該模組？", "再起動後に無効化しますか？") \
    X(CANOPUS_STR_MSG_ROLLBACK, "Restore previous verified version?", "恢复至该模块上一已验证版本？", "還原至該模組上一已驗證版本？", "前の検証済み版に復元しますか？") \
    X(CANOPUS_STR_MSG_REMOVE, "Delete this module after reboot? This cannot be undone.", "重启后彻底删除此模块？此操作不可撤销。", "重啟後徹底刪除此模組？此操作不可復原。", "再起動後に完全削除しますか？元に戻せません。") \
    X(CANOPUS_STR_MSG_EXIT_SAFE_KEEP, "Exit safe mode and resume modules after reboot?", "重启后退出安全模式，并尝试恢复运行？", "重啟後退出安全模式，並嘗試恢復運行？", "再起動後にセーフモードを終了し再開しますか？") \
    X(CANOPUS_STR_MSG_EXIT_SAFE_DISABLE, "Exit safe mode and disable all modules after reboot?", "重启后退出安全模式，并停用所有模块？", "重啟後退出安全模式，並停用所有模組？", "再起動後にセーフモードを終了し全無効化しますか？") \
    X(CANOPUS_STR_MSG_DEFAULT, "Confirm this operation?", "确认继续执行此操作？", "確認繼續執行此操作？", "この操作を実行しますか？") \
    X(CANOPUS_STR_DLG_CONFIRM_OP, "Confirm Action", "确认操作", "確認操作", "操作の確認") \
    X(CANOPUS_STR_BTN_CANCEL, "Cancel", "取消", "取消", "キャンセル") \
    X(CANOPUS_STR_BTN_CONFIRM, "Confirm", "确认", "確認", "確認") \
    /* Page titles */ \
    X(CANOPUS_STR_TITLE_CONFIRM, "Confirm", "确认", "確認", "確認") \
    X(CANOPUS_STR_TITLE_MODULES, "Modules", "模块", "模組", "モジュール") \
    X(CANOPUS_STR_TITLE_DEVICE_INFO, "Device Info", "设备信息", "裝置資訊", "デバイス情報")

#ifdef CANOPUS_HOST
#define CANOPUS_I18N_HOST_LIST(X) \
    X(CANOPUS_STR_TXT_HEADER, "== Canopus Manager ==\n", "== Canopus 管理器 ==\n", "== Canopus 管理器 ==\n", "== Canopus マネージャー ==\n") \
    X(CANOPUS_STR_TXT_TARGET, "Target   : ", "目标设备 : ", "目標裝置 : ", "ターゲット: ") \
    X(CANOPUS_STR_TXT_FIRMWARE, "\nFirmware : ", "\n固件     : ", "\n韌體     : ", "\nFW       : ") \
    X(CANOPUS_STR_TXT_FRAMEWORK, ")\nFramework: v", ")\n框架     : v", ")\n框架     : v", ")\nFWK      : v") \
    X(CANOPUS_STR_TXT_SAFE_BANNER, "** Safe Mode **\n", "** 安全模式 **\n", "** 安全模式 **\n", "** セーフモード **\n") \
    X(CANOPUS_STR_TXT_MODULES_HEADER, "== Modules ==\n", "== 模块列表 ==\n", "== 模組列表 ==\n", "== モジュール一覧 ==\n") \
    X(CANOPUS_STR_TXT_NONE, "(none)\n", "(无)\n", "(無)\n", "(なし)\n") \
    X(CANOPUS_STR_TXT_DETAIL_HEADER, "== Module Detail ==\n", "== 模块详情 ==\n", "== 模組詳情 ==\n", "== モジュール詳細 ==\n") \
    X(CANOPUS_STR_TXT_STATE_ROW, "\nState    : ", "\n状态     : ", "\n狀態     : ", "\n状態     : ") \
    X(CANOPUS_STR_TXT_CLASS_ROW, "\nClass    : ", "\n类别     : ", "\n類別     : ", "\n種別     : ") \
    X(CANOPUS_STR_TXT_VERSION_ROW, "\nVersion  : v", "\n版本     : v", "\n版本     : v", "\n版       : v") \
    X(CANOPUS_STR_TXT_OPS_ROW, "\nActions  : ", "\n可执行   : ", "\n可執行   : ", "\n操作     : ") \
    X(CANOPUS_STR_TXT_OP_ACTIVATE, "[Activate] ", "[立即激活] ", "[立即啟用] ", "[今すぐ起動] ") \
    X(CANOPUS_STR_TXT_OP_ENABLE, "[Enable] ", "[启用] ", "[啟用] ", "[有効化] ") \
    X(CANOPUS_STR_TXT_OP_DISABLE, "[Disable] ", "[禁用] ", "[停用] ", "[無効化] ") \
    X(CANOPUS_STR_TXT_OP_DISABLE_NEXT_BOOT, "[Disable on next boot] ", "[下次启动禁用] ", "[下次開機停用] ", "[次回起動時無効] ") \
    X(CANOPUS_STR_TXT_OP_ROLLBACK, "[Rollback] ", "[回滚] ", "[還原] ", "[ロールバック] ") \
    X(CANOPUS_STR_TXT_OP_REMOVE, "[Remove] ", "[移除] ", "[移除] ", "[削除] ") \
    X(CANOPUS_STR_TXT_OP_REMOVE_REBOOT, "[Remove & reboot] ", "[移除并重启] ", "[移除並重啟] ", "[削除して再起動] ") \
    X(CANOPUS_STR_TXT_LAST_OP, "\nLast op  : ", "\n上次操作 : ", "\n上次操作 : ", "\n前回操作 : ")
#else
#define CANOPUS_I18N_HOST_LIST(X)
#endif

#define CANOPUS_I18N_POOL_CAP 2560u

static uint32_t s_loaded_locale = CANOPUS_LOCALE_UNKNOWN;
static uint16_t s_offsets[CANOPUS_STR_DEVICE_COUNT];
static char s_pool[CANOPUS_I18N_POOL_CAP];
static uint8_t s_pool_valid = 0u;

static uint32_t read_le32(const uint8_t *b)
{
    return (uint32_t)b[0] | ((uint32_t)b[1] << 8) |
           ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
}

static int read_exact(
    int (*file_read)(void *cookie, int fd, void *buf, uint32_t size),
    void *cookie, int fd, void *buf, uint32_t size)
{
    uint8_t *dst = (uint8_t *)buf;
    uint32_t got = 0u;
    while (got < size) {
        int n = file_read(cookie, fd, dst + got, size - got);
        if (n <= 0) {
            return -1;
        }
        got += (uint32_t)n;
    }
    return 0;
}

static int skip_bytes(
    int (*file_read)(void *cookie, int fd, void *buf, uint32_t size),
    void *cookie, int fd, uint32_t count)
{
    uint8_t scratch[64];
    while (count > 0u) {
        uint32_t chunk = count > sizeof(scratch) ? (uint32_t)sizeof(scratch) : count;
        if (read_exact(file_read, cookie, fd, scratch, chunk) != 0) {
            return -1;
        }
        count -= chunk;
    }
    return 0;
}

int canopus_i18n_load(
    uint32_t locale,
    int (*file_open)(void *cookie, const char *path, uint32_t flags),
    int (*file_read)(void *cookie, int fd, void *buf, uint32_t size),
    int (*file_close)(void *cookie, int fd),
    void *cookie,
    uint32_t read_flag)
{
    uint32_t want = (locale == CANOPUS_LOCALE_ZH_CN ||
                     locale == CANOPUS_LOCALE_ZH_TW ||
                     locale == CANOPUS_LOCALE_JA_JP)
                        ? locale
                        : CANOPUS_LOCALE_EN_US;
    uint8_t hdr[12];
    uint32_t magic, str_count, lang_count;
    uint32_t pick_loc = CANOPUS_LOCALE_UNKNOWN, pick_off = 0u, pick_len = 0u;
    uint32_t en_off = 0u, en_len = 0u;
    uint32_t i, cur_pos;
    int fd;

    if (s_pool_valid && s_loaded_locale == want) {
        return 0;
    }
    if (file_open == 0 || file_read == 0 || file_close == 0) {
        return -1;
    }
    fd = file_open(cookie, CANOPUS_I18N_PACK_PATH, read_flag);
    if (fd < 0) {
        return -1;
    }
    if (read_exact(file_read, cookie, fd, hdr, sizeof(hdr)) != 0) {
        (void)file_close(cookie, fd);
        return -1;
    }
    magic = read_le32(hdr);
    str_count = read_le32(hdr + 4u);
    lang_count = read_le32(hdr + 8u);
    if (magic != CANOPUS_I18N_PACK_MAGIC ||
        str_count != (uint32_t)CANOPUS_STR_DEVICE_COUNT ||
        lang_count == 0u || lang_count > 16u) {
        (void)file_close(cookie, fd);
        return -1;
    }
    for (i = 0u; i < lang_count; i++) {
        uint8_t ent[12];
        uint32_t eloc, eoff, elen;
        if (read_exact(file_read, cookie, fd, ent, sizeof(ent)) != 0) {
            (void)file_close(cookie, fd);
            return -1;
        }
        eloc = read_le32(ent);
        eoff = read_le32(ent + 4u);
        elen = read_le32(ent + 8u);
        if (eloc == want) {
            pick_loc = eloc;
            pick_off = eoff;
            pick_len = elen;
        } else if (eloc == CANOPUS_LOCALE_EN_US) {
            en_off = eoff;
            en_len = elen;
        }
    }
    if (pick_loc == CANOPUS_LOCALE_UNKNOWN && en_len > 0u) {
        pick_loc = CANOPUS_LOCALE_EN_US;
        pick_off = en_off;
        pick_len = en_len;
    }
    cur_pos = 12u + lang_count * 12u;
    if (pick_loc == CANOPUS_LOCALE_UNKNOWN ||
        pick_off < cur_pos ||
        pick_len == 0u ||
        pick_len > (uint32_t)sizeof(s_pool) ||
        skip_bytes(file_read, cookie, fd, pick_off - cur_pos) != 0) {
        (void)file_close(cookie, fd);
        return -1;
    }
    /* Invalidate before overwriting s_pool so a failed load can never leave
     * stale s_offsets pointing into half-written or new pool bytes. */
    s_pool_valid = 0u;
    s_loaded_locale = CANOPUS_LOCALE_UNKNOWN;
    if (read_exact(file_read, cookie, fd, s_pool, pick_len) != 0) {
        (void)file_close(cookie, fd);
        return -1;
    }
    (void)file_close(cookie, fd);

    if (s_pool[pick_len - 1u] != '\0') {
        return -1;
    }
    {
        uint32_t off = 0u;
        for (i = 0u; i < (uint32_t)CANOPUS_STR_DEVICE_COUNT; i++) {
            if (off >= pick_len) {
                return -1;
            }
            s_offsets[i] = (uint16_t)off;
            while (off < pick_len && s_pool[off] != '\0') {
                off++;
            }
            if (off >= pick_len) {
                return -1;
            }
            off++;
        }
    }
    s_loaded_locale = pick_loc;
    s_pool_valid = 1u;
    return 0;
}

#ifdef CANOPUS_HOST
#define POOL_EN(id, en, zh, tw, ja) en "\0"
#define POOL_ZH(id, en, zh, tw, ja) zh "\0"
#define POOL_TW(id, en, zh, tw, ja) tw "\0"
#define POOL_JA(id, en, zh, tw, ja) ja "\0"

static const char k_pool_en[] =
    CANOPUS_I18N_DEVICE_LIST(POOL_EN) CANOPUS_I18N_HOST_LIST(POOL_EN);
static const char k_pool_zh[] =
    CANOPUS_I18N_DEVICE_LIST(POOL_ZH) CANOPUS_I18N_HOST_LIST(POOL_ZH);
static const char k_pool_tw[] =
    CANOPUS_I18N_DEVICE_LIST(POOL_TW) CANOPUS_I18N_HOST_LIST(POOL_TW);
static const char k_pool_ja[] =
    CANOPUS_I18N_DEVICE_LIST(POOL_JA) CANOPUS_I18N_HOST_LIST(POOL_JA);

static const char *const k_pools[LANG_COUNT] = {
    k_pool_en,
    k_pool_zh,
    k_pool_tw,
    k_pool_ja,
};

static uint32_t s_host_cached_lang = 0xFFFFFFFFu;
static uint16_t s_host_offsets[CANOPUS_STR_COUNT];
#endif

const char *canopus_tr(uint32_t locale, enum canopus_str_id id)
{
    if ((uint32_t)id >= (uint32_t)CANOPUS_STR_COUNT) {
        return "";
    }
#ifdef CANOPUS_HOST
    if ((uint32_t)id < (uint32_t)CANOPUS_STR_DEVICE_COUNT && s_pool_valid) {
        uint32_t want = (locale == CANOPUS_LOCALE_ZH_CN ||
                         locale == CANOPUS_LOCALE_ZH_TW ||
                         locale == CANOPUS_LOCALE_JA_JP)
                            ? locale
                            : CANOPUS_LOCALE_EN_US;
        if (want == s_loaded_locale) {
            return s_pool + s_offsets[(uint32_t)id];
        }
    }
    {
        uint32_t lang = LANG_EN;
        if (locale == CANOPUS_LOCALE_ZH_CN) {
            lang = LANG_ZH;
        } else if (locale == CANOPUS_LOCALE_ZH_TW) {
            lang = LANG_TW;
        } else if (locale == CANOPUS_LOCALE_JA_JP) {
            lang = LANG_JA;
        }
        if (lang != s_host_cached_lang) {
            const char *p = k_pools[lang];
            uint32_t off = 0u;
            uint32_t i;
            for (i = 0u; i < (uint32_t)CANOPUS_STR_COUNT; i++) {
                s_host_offsets[i] = (uint16_t)off;
                while (p[off] != '\0') {
                    off++;
                }
                off++;
            }
            s_host_cached_lang = lang;
        }
        return k_pools[lang] + s_host_offsets[(uint32_t)id];
    }
#else
    (void)locale;
    if (!s_pool_valid) {
        return "";
    }
    return s_pool + s_offsets[(uint32_t)id];
#endif
}
