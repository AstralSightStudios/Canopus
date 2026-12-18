/*
 * canopus_i18n.c — static zero-allocation UI string table for Canopus Manager.
 */
#include "canopus_i18n.h"

#define LANG_EN 0u
#define LANG_ZH 1u
#define LANG_COUNT 2u

static const char *const k_strings[CANOPUS_STR_COUNT][LANG_COUNT] = {
    /* States */
    [CANOPUS_STR_STATE_DISCOVERED]            = { "Discovered", "已发现" },
    [CANOPUS_STR_STATE_VERIFIED]              = { "Verified", "已验证" },
    [CANOPUS_STR_STATE_INSTALLED]             = { "Installed", "已安装" },
    [CANOPUS_STR_STATE_DISABLED]              = { "Disabled", "已禁用" },
    [CANOPUS_STR_STATE_ENABLED]               = { "Enabled", "已启用" },
    [CANOPUS_STR_STATE_LOADING]               = { "Loading", "加载中" },
    [CANOPUS_STR_STATE_PREPARING]             = { "Preparing", "准备中" },
    [CANOPUS_STR_STATE_READY]                 = { "Ready", "就绪" },
    [CANOPUS_STR_STATE_ACTIVE]                = { "Active", "运行中" },
    [CANOPUS_STR_STATE_STOPPING]              = { "Stopping", "停止中" },
    [CANOPUS_STR_STATE_DRAINING]              = { "Draining", "排空中" },
    [CANOPUS_STR_STATE_UNLOADED]              = { "Unloaded", "已卸载" },
    [CANOPUS_STR_STATE_BOOT_RESIDENT]         = { "Boot resident", "启动时常驻" },
    [CANOPUS_STR_STATE_DISABLED_NEXT_BOOT]    = { "Disabled next boot", "下次启动时禁用" },
    [CANOPUS_STR_STATE_FAILED]                = { "Failed", "运行失败" },
    [CANOPUS_STR_STATE_FAIL_STOP]             = { "Fail-stop", "故障停止" },
    [CANOPUS_STR_STATE_QUARANTINED_NEXT_BOOT] = { "Quarantined next boot", "下次启动时隔离" },
    [CANOPUS_STR_STATE_UPDATE_STAGED]         = { "Update staged", "更新已暂存" },
    [CANOPUS_STR_STATE_REBOOT_REQUIRED]       = { "Reboot required", "需要重启" },
    [CANOPUS_STR_STATE_REMOVE_PENDING]        = { "Remove pending", "等待移除" },

    /* Lifecycle classes */
    [CANOPUS_STR_LIFE_REMOVABLE]              = { "Removable", "可移除" },
    [CANOPUS_STR_LIFE_RESIDENT_AFTER_ACT]     = { "Resident after activation", "激活后常驻" },
    [CANOPUS_STR_LIFE_ALWAYS_RESIDENT]        = { "Always resident", "始终常驻" },
    [CANOPUS_STR_LIFE_PATCH_REBOOT]           = { "Patch / reboot required", "需补丁/重启" },

    /* Overview / framework / error formatting */
    [CANOPUS_STR_OVERVIEW_INSTALLED_SEP]      = { " installed / ", " 已装 / " },
    [CANOPUS_STR_OVERVIEW_RUNNING_SUFFIX]     = { " active", " 运行" },
    [CANOPUS_STR_FRAMEWORK_PREFIX]            = { "v1 / rev ", "版本 1 / 修订号 " },
    [CANOPUS_STR_ERR_GENERIC]                 = { "Error", "错误" },
    [CANOPUS_STR_ERR_STAGE]                   = { "Stage failed", "暂存失败" },
    [CANOPUS_STR_ERR_LOAD]                    = { "Load failed", "加载失败" },
    [CANOPUS_STR_ERR_REG_CORRUPT]             = { "Registry corrupt", "注册表损坏" },
    [CANOPUS_STR_ERR_REG]                     = { "Registry error", "注册表错误" },
    [CANOPUS_STR_ERR_BAD_DESC]                = { "Invalid descriptor", "描述无效" },
    [CANOPUS_STR_ERR_ACTIVATE]                = { "Activate failed", "激活失败" },
    [CANOPUS_STR_ERR_UNSUPPORTED]             = { "Unsupported", "服务不支持" },

    /* Persistence stages */
    [CANOPUS_STR_PERSIST_READY]               = { "Ready", "就绪" },
    [CANOPUS_STR_PERSIST_OPEN_TMP]            = { "Open temp file", "打开临时文件" },
    [CANOPUS_STR_PERSIST_WRITE_TMP]           = { "Write temp file", "写入临时文件" },
    [CANOPUS_STR_PERSIST_CLOSE_TMP]           = { "Close temp file", "关闭临时文件" },
    [CANOPUS_STR_PERSIST_VERIFY_TMP]          = { "Verify temp file", "验证临时文件" },
    [CANOPUS_STR_PERSIST_RENAME]              = { "Rename registry", "重命名注册表" },
    [CANOPUS_STR_PERSIST_VERIFY_FINAL]        = { "Verify final registry", "验证最终注册表" },
    [CANOPUS_STR_PERSIST_RESTORE_OPEN]        = { "Open registry at boot", "启动时打开注册表" },
    [CANOPUS_STR_PERSIST_RESTORE_READ]        = { "Read registry at boot", "启动时读取注册表" },

    /* Operation results */
    [CANOPUS_STR_RES_UNKNOWN]                 = { "Unknown result", "未知结果" },
    [CANOPUS_STR_RES_REJECTED]                = { "Rejected", "操作被拒绝" },
    [CANOPUS_STR_RES_FAILED]                  = { "Failed", "操作失败" },
    [CANOPUS_STR_RES_DISALLOWED]              = { "Disallowed", "操作未允许" },
    [CANOPUS_STR_RES_CODE_PREFIX]             = { " (code ", " (状态码 " },

    /* Safe mode reasons */
    [CANOPUS_STR_SAFE_USER]                   = { "Entered by user", "用户主动进入" },
    [CANOPUS_STR_SAFE_BOOT_FAIL]              = { "Repeated boot failures", "模块连续启动失败" },
    [CANOPUS_STR_SAFE_INCOMPLETE]             = { "Previous boot incomplete", "上次启动未完成" },
    [CANOPUS_STR_SAFE_REG_CORRUPT]            = { "Registry corrupted", "模块注册表损坏" },
    [CANOPUS_STR_SAFE_PROTO_MISMATCH]         = { "Framework mismatch", "框架协议不匹配" },
    [CANOPUS_STR_SAFE_UNKNOWN]                = { "Unknown reason", "原因未知" },

    /* Module detail phrases */
    [CANOPUS_STR_MOD_SAFE_SKIP]               = { "Safe mode (skipped)", "安全模式，暂不加载" },
    [CANOPUS_STR_MOD_CRASH_DISABLED]          = { "Disabled (crash loop)", "因连续启动失败已停用" },
    [CANOPUS_STR_MOD_ROLLBACK_PREFIX]         = { "Rolled back to v", "已自动回退到版本 " },
    [CANOPUS_STR_MOD_VERSION_SEP]             = { " / v", " / 版本 " },

    /* Device / alert / actions */
    [CANOPUS_STR_SEC_SAFE_MODE]               = { "Safe Mode", "安全模式" },
    [CANOPUS_STR_LBL_REASON]                  = { "Reason", "原因" },
    [CANOPUS_STR_TXT_SAFE_EXPLANATION]        = { "Modules remain installed but are not loaded.", "模块仍已安装，本次暂不加载。" },
    [CANOPUS_STR_ACT_EXIT_SAFE_KEEP]          = { "Exit Safe Mode", "退出安全模式" },
    [CANOPUS_STR_DET_REBOOT_RESUME]           = { "Resume after reboot", "重启后恢复运行" },
    [CANOPUS_STR_ACT_EXIT_SAFE_DISABLE]       = { "Exit & Disable All", "退出并停用全部模块" },
    [CANOPUS_STR_SEC_ALERT]                   = { "Alerts", "异常提示" },
    [CANOPUS_STR_LBL_SYS_ERROR]               = { "System Error", "系统错误" },
    [CANOPUS_STR_LBL_LAST_OP]                 = { "Last Op", "上次操作" },
    [CANOPUS_STR_LBL_MOD_QUERY]               = { "Module Query", "模块查询" },
    [CANOPUS_STR_SLOT_PREFIX]                 = { "Slot ", "槽位 " },
    [CANOPUS_STR_SLOT_READ_FAIL_SEP]          = { " read failed (", " 读取失败 (" },
    [CANOPUS_STR_SEC_MANAGE]                  = { "Manage", "管理" },
    [CANOPUS_STR_ACT_MODULES]                 = { "Modules", "模块" },
    [CANOPUS_STR_ACT_INSTALL_PKG]             = { "Install Package", "安装软件包" },
    [CANOPUS_STR_ACT_DEVICE_INFO]             = { "Device Info", "设备信息" },

    /* Device info page */
    [CANOPUS_STR_LBL_TARGET]                  = { "Target", "目标设备" },
    [CANOPUS_STR_LBL_FIRMWARE]                = { "Firmware", "固件" },
    [CANOPUS_STR_LBL_BUILD]                   = { "Build", "构建" },
    [CANOPUS_STR_LBL_FRAMEWORK]               = { "Framework", "框架" },
    [CANOPUS_STR_LBL_MANAGER]                 = { "Manager", "管理器" },
    [CANOPUS_STR_VAL_NATIVE_ABI]              = { "Native UI ABI 2.0", "原生 UI ABI 2.0" },
    [CANOPUS_STR_LBL_REGISTRY]                = { "Registry", "注册表" },
    [CANOPUS_STR_LBL_FS_ERRNO]                = { "FS Errno", "文件系统错误号" },
    [CANOPUS_STR_LBL_VERIFIED_SAVES]          = { "Verified Saves", "已验证保存次数" },

    /* Module list / detail */
    [CANOPUS_STR_TXT_NO_MODULES]              = { "No modules installed", "暂无已安装模块" },
    [CANOPUS_STR_TXT_UNNAMED_MODULE]          = { "Unnamed module", "未命名模块" },
    [CANOPUS_STR_LBL_STATE]                   = { "State", "状态" },
    [CANOPUS_STR_LBL_LIFECYCLE]               = { "Lifecycle", "生命周期" },
    [CANOPUS_STR_LBL_MODULE_ERROR]            = { "Module Error", "模块错误" },
    [CANOPUS_STR_ACT_OPEN_UI]                 = { "Open UI", "打开界面" },
    [CANOPUS_STR_ACT_ACTIVATE]                = { "Activate Now", "立即激活" },
    [CANOPUS_STR_ACT_ENABLE]                  = { "Enable", "启用" },
    [CANOPUS_STR_DET_REBOOT_EFFECTIVE]        = { "Effective after reboot", "重启后生效" },
    [CANOPUS_STR_DET_BOOT_AUTOLOAD]           = { "Load automatically at boot", "开机自动加载" },
    [CANOPUS_STR_ACT_ROLLBACK]                = { "Rollback", "回滚" },
    [CANOPUS_STR_DET_REBOOT_ROLLBACK]         = { "Restore previous on reboot", "重启后恢复上一版本" },
    [CANOPUS_STR_ACT_DISABLE]                 = { "Disable", "禁用" },
    [CANOPUS_STR_DET_REBOOT_DISABLE]          = { "Disable after reboot", "重启后停用" },
    [CANOPUS_STR_ACT_REMOVE]                  = { "Remove", "移除" },

    /* Confirmations */
    [CANOPUS_STR_MSG_ACTIVATE]                = { "Run module now? Resident modules need a reboot to stop.", "立即运行模块？常驻模块需重启才能停用。" },
    [CANOPUS_STR_MSG_INSTALL]                 = { "Install staged module package?", "安装已暂存的模块包？" },
    [CANOPUS_STR_MSG_ENABLE]                  = { "Enable this module on next reboot?", "下次重启时启用该模块？" },
    [CANOPUS_STR_MSG_DISABLE]                 = { "Disable this module after reboot?", "重启后停用该模块？" },
    [CANOPUS_STR_MSG_ROLLBACK]                = { "Restore previous verified version?", "恢复至该模块上一已验证版本？" },
    [CANOPUS_STR_MSG_REMOVE]                  = { "Delete this module after reboot? This cannot be undone.", "重启后彻底删除此模块？此操作不可撤销。" },
    [CANOPUS_STR_MSG_EXIT_SAFE_KEEP]          = { "Exit safe mode and resume modules after reboot?", "重启后退出安全模式，并尝试恢复运行？" },
    [CANOPUS_STR_MSG_EXIT_SAFE_DISABLE]       = { "Exit safe mode and disable all modules after reboot?", "重启后退出安全模式，并停用所有模块？" },
    [CANOPUS_STR_MSG_DEFAULT]                 = { "Confirm this operation?", "确认继续执行此操作？" },
    [CANOPUS_STR_DLG_CONFIRM_OP]              = { "Confirm Action", "确认操作" },
    [CANOPUS_STR_BTN_CANCEL]                  = { "Cancel", "取消" },
    [CANOPUS_STR_BTN_CONFIRM]                 = { "Confirm", "确认" },

    /* Page titles */
    [CANOPUS_STR_TITLE_CONFIRM]               = { "Confirm", "确认" },
    [CANOPUS_STR_TITLE_MODULES]               = { "Modules", "模块" },
    [CANOPUS_STR_TITLE_DEVICE_INFO]           = { "Device Info", "设备信息" },

#ifdef CANOPUS_HOST
    /* Legacy host text UI (canopus_manager.c) */
    [CANOPUS_STR_TXT_HEADER]                  = { "== Canopus Manager ==\n", "== Canopus 管理器 ==\n" },
    [CANOPUS_STR_TXT_TARGET]                  = { "Target   : ", "目标设备 : " },
    [CANOPUS_STR_TXT_FIRMWARE]                = { "\nFirmware : ", "\n固件     : " },
    [CANOPUS_STR_TXT_FRAMEWORK]               = { ")\nFramework: v", ")\n框架     : v" },
    [CANOPUS_STR_TXT_SAFE_BANNER]             = { "** Safe Mode **\n", "** 安全模式 **\n" },
    [CANOPUS_STR_TXT_MODULES_HEADER]          = { "== Modules ==\n", "== 模块列表 ==\n" },
    [CANOPUS_STR_TXT_NONE]                    = { "(none)\n", "(无)\n" },
    [CANOPUS_STR_TXT_DETAIL_HEADER]           = { "== Module Detail ==\n", "== 模块详情 ==\n" },
    [CANOPUS_STR_TXT_STATE_ROW]               = { "\nState    : ", "\n状态     : " },
    [CANOPUS_STR_TXT_CLASS_ROW]               = { "\nClass    : ", "\n类别     : " },
    [CANOPUS_STR_TXT_VERSION_ROW]             = { "\nVersion  : v", "\n版本     : v" },
    [CANOPUS_STR_TXT_OPS_ROW]                 = { "\nActions  : ", "\n可执行   : " },
    [CANOPUS_STR_TXT_OP_ACTIVATE]             = { "[Activate] ", "[立即激活] " },
    [CANOPUS_STR_TXT_OP_ENABLE]               = { "[Enable] ", "[启用] " },
    [CANOPUS_STR_TXT_OP_DISABLE]              = { "[Disable] ", "[禁用] " },
    [CANOPUS_STR_TXT_OP_DISABLE_NEXT_BOOT]    = { "[Disable on next boot] ", "[下次启动禁用] " },
    [CANOPUS_STR_TXT_OP_ROLLBACK]             = { "[Rollback] ", "[回滚] " },
    [CANOPUS_STR_TXT_OP_REMOVE]               = { "[Remove] ", "[移除] " },
    [CANOPUS_STR_TXT_OP_REMOVE_REBOOT]        = { "[Remove & reboot] ", "[移除并重启] " },
    [CANOPUS_STR_TXT_LAST_OP]                 = { "\nLast op  : ", "\n上次操作 : " },
#endif
};

const char *canopus_tr(uint32_t locale, enum canopus_str_id id)
{
    uint32_t lang = (locale == CANOPUS_LOCALE_ZH_CN) ? LANG_ZH : LANG_EN;
    if ((uint32_t)id >= (uint32_t)CANOPUS_STR_COUNT) {
        return "";
    }
    return k_strings[(uint32_t)id][lang];
}
