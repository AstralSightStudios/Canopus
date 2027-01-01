-- Production Canopus installer for Xiaomi Band 11 (212x520, LuaLVGL v9).
--
-- Run performs, in order:
--   NSH mw/exec stage-1 -> stage-2 -> Supervisor constructor
--   -> apply restored boot intents -> INSTALL 0 -> 1 -> 2.
-- Loading happens only after the explicit install tap. After the Supervisor is
-- available, registration runs on the same UI thread through LuaLVGL timers.
-- Each checkpoint paints a log line before the next operation. The native
-- cache/exec sequence remains synchronous and has no yield inside it.

-- @CANOPUS_VERSION@
-- @CANOPUS_RECOVERY@
-- @CANOPUS_PROFILE@
-- @CANOPUS_NATIVE_LOADER@
-- @CANOPUS_PROGRESS@
-- @CANOPUS_UI@

-- pmain's root argument is live only during entry-script evaluation.
local PROFILE, profile_error = recovery.select_profile(PROFILES)
local recovery_ok, recovery_result, recovery_message = false, profile_error, nil
if PROFILE then
    recovery_ok, recovery_result, recovery_message = pcall(recovery.recover, PROFILE)
end
local recovered = recovery_ok and type(recovery_result) == "function"
local execute = recovered and recovery_result or nil
local recovery_error
if not recovered then recovery_error = tostring(recovery_ok and recovery_message or recovery_result) end
local control_open
if recovered and type(debug.getupvalue) == "function" then
    local _, original = debug.getupvalue(io.open, 1)
    local address = type(original) == "function" and (tostring(original):match("0[xX](%x+)$") or tostring(original):match(":%s*(%x+)$"))
    if address and (tonumber(address, 16) & ~1) == PROFILE.io_open then
        control_open = original
    end
end
local lvgl = require("lvgl")

local VERSION_LABEL = "v" .. CANOPUS_VERSION
local TARGET_ID = PROFILE and PROFILE.target_id
local FIRMWARE_VERSION = PROFILE and PROFILE.firmware_version
local MANAGER_ICON_RESOURCE = SCRIPT_PATH .. "manager_icon.bin"
local MANAGER_ICON_PATH = "/data/canopus/manager_icon.bin"
local DEVICE_PATH = "/dev/canopus"
local MODULE_MIN_SIZE = 512
local MODULE_MAX_SIZE = 262144
local CPC2_MAGIC = 0x43504332
local CPC2_HEADER = 36
local CPC2_ABI_MAJOR = 2
local CMD_QUERY_DEVICE = 9
local CMD_INSTALL = 13           -- NATIVE_STAGE: payload-free INSTALL stages 0..2
local CMD_RESTORE_AFTER_BOOT = 14
local CMD_OPEN_MANAGER = 29
local RESULT_COMPLETED = 5
local request_id = 0

local target_id
local profile
local stage1_resource
local stage2_resource
local supervisor_resource
local boot_resource
local primary_mode = "install"
local runner, operation, current_step, module_warning
local resources_available = false
local ui

local function tr(key, ...)
    return installer_ui.tr(key, ...)
end

local function checkpoint(text, level)
    runner.checkpoint({ text = tostring(text), level = level or "info" })
end
local function check(ok, message) if not ok then error(message, 0) end end

local function run(command)
    print("[canopus-installer-prod:band11] exec: " .. command)
    if type(execute) ~= "function" then return false end
    local ok = execute(command)
    return ok == true or ok == 0
end

local function read_all(path, mode)
    if type(io) ~= "table" or type(io.open) ~= "function" then return nil end
    local file = io.open(path, mode or "rb")
    if not file then return nil end
    local content = file:read("*a")
    file:close()
    return content
end

local function write_all(path, content)
    local file = io.open(path, "wb")
    if not file then return false end
    local write_ok, write_result = pcall(file.write, file, content)
    local close_ok, close_result = pcall(file.close, file)
    return write_ok and write_result ~= nil and close_ok and close_result ~= nil
end

local function load_profile(selected_target)
    local path = SCRIPT_PATH .. "canopus_loader_profile-" .. selected_target .. ".bin"
    local source = read_all(path, "r")
    if type(source) ~= "string" then return nil end
    local compiler = loadstring or load
    if type(compiler) ~= "function" then return nil end
    local compiled, chunk = pcall(compiler, source)
    if not compiled or type(chunk) ~= "function" then return nil end
    local loaded, value = pcall(chunk)
    if not loaded or type(value) ~= "table"
        or value.target_id ~= selected_target
        or value.status ~= "STATIC_RECOVERED"
        or type(value.device_status) ~= "string"
        or (value.cave_original_known ~= nil
            and type(value.cave_original_known) ~= "boolean")
        or value.loader_family ~= "lua-owned-stage1-stage2" then
        return nil
    end
    return value
end

local function select_target()
    local loaded_profile = load_profile(TARGET_ID)
    if not loaded_profile then return false end
    target_id = TARGET_ID
    profile = loaded_profile
    stage1_resource = SCRIPT_PATH .. "canopus_stage1-" .. target_id .. ".bin"
    stage2_resource = SCRIPT_PATH .. "canopus_stage2-" .. target_id .. ".bin"
    supervisor_resource = SCRIPT_PATH .. "canopus_supervisor-" .. target_id .. ".bin"
    boot_resource = SCRIPT_PATH .. "canopus_boot-" .. target_id .. ".bin"
    return true
end

local function verify_module_file(path)
    if type(io) ~= "table" or type(io.open) ~= "function" then
        return false, "io.open unavailable"
    end
    local file = io.open(path, "rb")
    if not file then return false, "missing exact Band 11 Supervisor" end
    local header = file:read(20)
    local size = file:seek("end")
    file:close()
    if type(header) ~= "string" or #header ~= 20
        or header:sub(1, 4) ~= "\127ELF"
        or header:byte(5) ~= 1 or header:byte(6) ~= 1
        or header:byte(7) ~= 1 then
        return false, "resource is not ELF32 little-endian"
    end
    local elf_type = header:byte(17) + header:byte(18) * 0x100
    local machine = header:byte(19) + header:byte(20) * 0x100
    if elf_type ~= 1 or machine ~= 40 then
        return false, "resource is not relocatable ARM ELF"
    end
    if type(size) ~= "number" or size < MODULE_MIN_SIZE
        or size > MODULE_MAX_SIZE then
        return false, "unexpected supervisor size"
    end
    return true
end

local function resources_ready()
    if type(profile) ~= "table" then return false end
    for _, item in ipairs({
        { stage1_resource, "r", tr("check_stage1") },
        { stage2_resource, "rb", tr("check_stage2") },
        { supervisor_resource, "rb", tr("check_supervisor") },
    }) do
        checkpoint(item[3])
        local file = io.open(item[1], item[2])
        if not file then return false end
        file:close()
    end
    checkpoint(tr("check_sup_format"))
    return verify_module_file(supervisor_resource)
end

local function supervisor_present()
    local file = control_open(DEVICE_PATH, "rb")
    if not file then return false end
    file:close()
    return true
end

local function load_supervisor()
    return native_loader.load(profile, stage1_resource, stage2_resource,
        supervisor_resource, run, read_all, write_all, checkpoint)
end

local function stage_manager_icon()
    checkpoint(tr("read_mgr_icon"))
    local content = read_all(MANAGER_ICON_RESOURCE, "rb")
    if type(content) ~= "string" or #content < 13
        or content:byte(1) ~= 0x19 then
        return false, "missing or invalid manager_icon.bin"
    end
    local width = content:byte(5) + content:byte(6) * 0x100
    local height = content:byte(7) + content:byte(8) * 0x100
    if width < 1 or height < 1 or #content ~= 12 + width * height * 4 then
        return false, "manager_icon.bin size mismatch"
    end
    checkpoint(tr("write_mgr_icon"))
    local output = io.open(MANAGER_ICON_PATH, "wb")
    if not output then
        checkpoint(tr("create_mgr_dir"))
        if not run("mkdir /data/canopus") then
            return false, "cannot create /data/canopus"
        end
        checkpoint(tr("rewrite_mgr_icon"))
        output = io.open(MANAGER_ICON_PATH, "wb")
    end
    if not output then return false, "cannot stage Manager icon" end
    local write_ok, write_result = pcall(output.write, output, content)
    local close_ok, close_result = pcall(output.close, output)
    if not write_ok or write_result == nil or not close_ok or close_result == nil then
        return false, "Manager icon write failed"
    end
    checkpoint(tr("verify_mgr_icon"))
    if read_all(MANAGER_ICON_PATH, "rb") ~= content then
        return false, "Manager icon verification failed"
    end
    checkpoint(tr("prep_ext_dir"))
    run("mkdir /data/canopus/inbox")
    checkpoint(tr("mgr_icon_ready"), "ok")
    return true
end

local function stage_boot_files(target, fp)
    local boot_bin = read_all(boot_resource, "rb")
    if not boot_bin then
        return true
    end
    checkpoint(tr("prep_boot_payload"))
    local files = {
        { "/data/canopus/stage1.bin", read_all(stage1_resource, "rb") },
        { "/data/canopus/stage2.bin", read_all(stage2_resource, "rb") },
        { "/data/canopus/supervisor.elf", read_all(supervisor_resource, "rb") },
        { "/data/canopus/boot.lua", boot_bin },
        { "/data/canopus/boot.target", target },
        { "/data/canopus/b", "sleep 30\nlua /data/canopus/boot.lua\n" },
    }
    for _, item in ipairs(files) do
        if type(item[2]) ~= "string" then return false, "missing boot payload: " .. item[1] end
        local output = io.open(item[1], "wb")
        if not output then return false, "cannot stage " .. item[1] end
        local write_ok, write_result = pcall(output.write, output, item[2])
        local close_ok, close_result = pcall(output.close, output)
        if not write_ok or write_result == nil or not close_ok or close_result == nil
            or read_all(item[1], "rb") ~= item[2] then
            return false, "cannot write " .. item[1]
        end
    end
    pcall(os.remove, "/data/canopus/boot.pending")
    if fp then installer_ui.write_staged_id(fp) end
    checkpoint(tr("boot_payload_written"), "ok")
    return true
end

local function signed32(value)
    if value >= 0x80000000 then return value - 0x100000000 end
    return value
end

local function u32le(raw, offset)
    return (string.unpack("<I4", raw, offset + 1))
end

-- One CPC2 request and its reply, kept together: /dev/canopus has a shared
-- result mailbox, so nothing may yield between the write and the read.
local function exchange(command, payload, reply_size)
    payload = payload or ""
    request_id = request_id + 1
    local request = string.pack("<I4I2I2I2I2I4I4I4I4I4I4", CPC2_MAGIC, CPC2_HEADER,
        1, CPC2_ABI_MAJOR, 0, CPC2_HEADER + #payload, command, request_id, 0, 0, #payload) .. payload
    local file = control_open(DEVICE_PATH, "wb")
    if not file then return nil, "cannot open /dev/canopus" end
    local write_ok, write_result, write_error = pcall(file.write, file, request)
    pcall(file.close, file)
    if not write_ok then return nil, "write: " .. tostring(write_error) end
    if write_result == nil then
        return nil, "write: " .. tostring(write_error or "rejected")
    end
    file = control_open(DEVICE_PATH, "rb")
    if not file then return nil, "cannot open /dev/canopus" end
    local reply = file:read(reply_size)
    file:close()
    if type(reply) ~= "string" or #reply ~= reply_size
        or u32le(reply, 0) ~= CPC2_MAGIC or u32le(reply, 16) ~= command
        or u32le(reply, 20) ~= request_id then
        return nil, string.format("supervisor reply ABI mismatch (want %d, got %s)",
            reply_size, type(reply) == "string" and #reply or type(reply))
    end
    return reply
end

local function device_error()
    local reply = exchange(CMD_QUERY_DEVICE, nil, CPC2_HEADER + 88) -- CQD1 payload: 88 bytes
    return reply and signed32(u32le(reply, CPC2_HEADER + 24)) or 0
end

local ERROR_HINTS = {
    [-26] = tr("err_26"),
    [-21] = tr("err_21"),
    [-22] = tr("err_22"),
    [-25] = tr("err_25"),
    [-11] = tr("err_11"),
    [-6]  = tr("err_6"),
}

local function execute_step(command, arg0, description)
    checkpoint(description)
    local reply, message = exchange(command,
        command == CMD_INSTALL and string.pack("<I4", arg0 or 0) or nil, CPC2_HEADER)
    if not reply then return false, message end
    local result = u32le(reply, 28)
    if result ~= RESULT_COMPLETED then
        local code = device_error()
        local hint = ERROR_HINTS[code]
        return false, string.format("result=%d error=%d%s", result, code,
            hint and ("\n" .. hint) or "")
    end
    checkpoint(tr("step_done", description), "ok")
    return true
end

-- Register Manager first so the native Manager UI stays accessible even if a
-- third-party module fails activation or launcher publication during restore.
local steps = {
    { command = CMD_INSTALL, arg0 = 0,
      progress = tr("step_register_mgr"), critical = true },
    { command = CMD_RESTORE_AFTER_BOOT, arg0 = 0,
      progress = tr("step_restore_mods"), critical = false },
    { command = CMD_INSTALL, arg0 = 1,
      progress = tr("step_register_pages"), critical = false },
    { command = CMD_INSTALL, arg0 = 2,
      progress = tr("step_update_apps"), critical = false },
}

local function open_manager()
    local reply, message = exchange(CMD_OPEN_MANAGER, nil, CPC2_HEADER)
    if not reply then return false, message end
    local result = u32le(reply, 28)
    if result ~= RESULT_COMPLETED then
        local code = device_error()
        return false, string.format("result=%d error=%d", result, code)
    end
    return true
end

local expected_fp = nil

local function primary_label()
    if primary_mode == "open" then return tr("open_canopus") end
    if primary_mode == "reboot_update" then return tr("reboot_to_update") end
    if primary_mode == "reboot" then return tr("reboot_device") end
    if primary_mode == "update_ready" then return tr("complete_update") end
    return tr("install_canopus")
end

local function primary_confirm()
    if primary_mode == "reboot_update" or primary_mode == "reboot" then
        return tr("tap_again_reboot")
    end
    return nil
end

local function sync_idle_status()
    local state = installer_ui.check_runtime_state(supervisor_present(), expected_fp)
    if state == "running" then
        primary_mode = "open"
        ui.set_status("ok", tr("status_running"), VERSION_LABEL)
    elseif state == "update_reboot" then
        primary_mode = "reboot_update"
        ui.set_status("warn", tr("status_reboot_update"), tr("sub_reboot_update"))
    elseif state == "update_ready" then
        primary_mode = "update_ready"
        ui.set_status("idle", tr("status_update_ready"), VERSION_LABEL)
    else
        primary_mode = "install"
        ui.set_status("idle", tr("status_not_installed"), VERSION_LABEL)
    end
end

local function update_rows()
    local ready = resources_available and operation == nil
    ui.set_install_row(primary_label(), ready and primary_mode ~= "disabled", primary_confirm())
    ui.set_clear_enabled(ready)
    ui.set_log_enabled(ready)
end

local function run_all_steps()
    for _, step in ipairs(steps) do
        local ok, err = execute_step(step.command, step.arg0, step.progress)
        if not ok then
            if step.critical then
                error(err, 0)
            end
            module_warning = module_warning or (step.progress .. ": " .. tostring(err))
            checkpoint(tr("step_warn", step.progress, tostring(err)), "warn")
        end
    end
    if module_warning then
        return tr("install_done_warn_msg")
    end
    return tr("install_done_msg")
end

local function start_operation(name, work)
    if operation then return false end
    operation, current_step = name, nil
    update_rows()
    local ok, message = runner.start(work)
    if not ok then
        operation = nil
        if name == "startup" then
            ui.set_status("err", tr("start_failed"), tr("timer_unavail"))
        else
            primary_mode = "disabled"
            ui.set_log_title(tr("start_failed"))
            ui.append_log(tr("log_timer_err", tostring(message)), "err")
            ui.set_log_busy(false)
            ui.set_status("err", tr("exec_failed"), tr("check_logs"))
        end
        update_rows()
        return false
    end
    return true
end

local function click_install()
    if operation or not resources_available or primary_mode == "disabled" then return end
    if primary_mode == "open" then
        local ok, message = open_manager()
        if not ok then
            ui.open_log(tr("open_failed"), not ui.has_logs())
            ui.set_log_busy(false)
            ui.append_log(tr("log_open_err", tostring(message)), "err")
            update_rows()
        end
        return
    end
    if primary_mode == "reboot_update" then
        ui.open_log(tr("preparing_update"), true)
        ui.set_log_busy(true)
        ui.append_log("Canopus " .. VERSION_LABEL, "dim")
        ui.append_log(tr("target_fmt", tostring(target_id)), "dim")
        ui.append_log(tr("update_old_running"), "warn")
        start_operation("reboot", function()
            checkpoint(tr("recheck_sup_file"))
            check(verify_module_file(supervisor_resource))
            check(stage_manager_icon())
            check(installer_ui.stage_i18n_pack(SCRIPT_PATH))
            if installer_ui.has_pinned_boot_files() then
                check(stage_boot_files(target_id, expected_fp))
                checkpoint(tr("update_boot_synced"), "ok")
            end
            checkpoint(tr("update_rebooting"), "warn")
            run("reboot")
            return tr("update_reboot_manual")
        end)
        return
    end
    if primary_mode == "reboot" then
        ui.open_log(tr("rebooting_title"), true)
        ui.set_log_busy(true)
        ui.append_log("Canopus " .. VERSION_LABEL, "dim")
        start_operation("reboot", function()
            checkpoint(tr("reboot_only_msg"), "warn")
            run("reboot")
            return tr("update_reboot_manual")
        end)
        return
    end
    if profile.device_status == "DEVICE_REJECTED" then
        primary_mode = "disabled"
        ui.open_log(tr("install_blocked"), true)
        ui.set_log_busy(false)
        ui.append_log(tr("log_cand_rejected"), "err")
        ui.set_status("err", tr("load_blocked"), tr("cand_rejected"))
        update_rows()
        return
    end
    module_warning = nil
    ui.open_log(tr("installing"), true)
    ui.set_log_busy(true)
    ui.append_log("Canopus " .. VERSION_LABEL, "dim")
    ui.append_log(tr("target_fmt", tostring(target_id)), "dim")
    start_operation("run", function()
        checkpoint(tr("recheck_sup_file"))
        check(verify_module_file(supervisor_resource))
        check(stage_manager_icon())
        check(installer_ui.stage_i18n_pack(SCRIPT_PATH))
        checkpoint(tr("check_env_loaded"))
        if not supervisor_present() then
            check(load_supervisor())
            checkpoint(tr("verify_env_ready"))
            check(supervisor_present(), "no /dev/canopus")
            installer_ui.write_loaded_id(expected_fp)
            checkpoint(tr("sup_ready"), "ok")
        else
            checkpoint(tr("dev_exists_skip"), "ok")
        end
        check(stage_boot_files(target_id, expected_fp))
        return run_all_steps()
    end)
end

local function click_clear()
    if operation or not resources_available then return end
    ui.open_log(tr("clearing"), true)
    ui.set_log_busy(true)
    ui.append_log("Canopus " .. VERSION_LABEL, "dim")
    ui.append_log(tr("op_clear_data"), "dim")
    start_operation("clear", function()
        checkpoint(tr("removing_data"))
        check(run("rm -r /data/canopus"), tr("clear_cmd_failed"))
        checkpoint(tr("data_removed"), "ok")
        if supervisor_present() then
            return tr("cleared_reboot_msg")
        end
        return tr("cleared_ready_msg")
    end)
end

ui = installer_ui.create(lvgl, {
    title = "Canopus",
    script_path = SCRIPT_PATH,
    on_install = click_install,
    on_clear = click_clear,
})

if not recovered or not control_open then
    ui.set_status("err", tr("fw_unsupported"), FIRMWARE_VERSION or tr("ver_mismatch"))
    ui.set_install_row(tr("install_canopus"), false)
    ui.set_clear_enabled(false)
    ui.set_log_enabled(false)
    if recovery_error then print("[canopus-installer-prod:band11] startup failed: " .. recovery_error) end
    return
end

runner = progress.new(lvgl, function(entry)
    local text = type(entry) == "table" and entry.text or tostring(entry)
    local level = type(entry) == "table" and entry.level or "info"
    current_step = text
    if operation ~= "startup" then
        ui.append_log(text, level)
    end
end, function(success, message)
    local completed = operation
    operation = nil
    if completed == "startup" then
        resources_available = success
        if success then
            sync_idle_status()
        else
            primary_mode = "disabled"
            ui.set_status("err", tr("pkg_error"), tr("res_incomplete"))
        end
    elseif completed == "reboot" then
        ui.set_log_busy(false)
        ui.set_log_title(tr("need_reboot"))
        ui.append_log(tostring(message), "warn")
        ui.append_log(tr("log_back_hint"), "dim")
    elseif completed == "run" then
        ui.set_log_busy(false)
        if success then
            primary_mode = "open"
            ui.set_log_title(module_warning and tr("install_warn_title") or tr("install_done_title"))
            ui.append_log(tostring(message), module_warning and "warn" or "ok")
            ui.append_log(tr("log_back_hint"), "dim")
            ui.set_status(module_warning and "warn" or "ok", tr("status_running"),
                module_warning and tr("status_mod_warn") or VERSION_LABEL)
        else
            primary_mode = "disabled"
            ui.set_log_title(tr("install_failed_title"))
            ui.append_log(tr("failed_step_fmt", tostring(current_step or tr("init_step"))), "err")
            ui.append_log(tostring(message), "err")
            ui.append_log(tr("reboot_retry_hint"), "warn")
            ui.set_status("err", tr("install_failed_title"), tr("reboot_retry_sub"))
        end
    elseif completed == "clear" then
        ui.set_log_busy(false)
        if success then
            ui.set_log_title(tr("clear_done_title"))
            ui.append_log(tostring(message), "ok")
            if supervisor_present() then
                primary_mode = "reboot"
                ui.set_status("warn", tr("need_reboot"), tr("env_cleared"))
            else
                primary_mode = "install"
                ui.set_status("idle", tr("status_not_installed"), VERSION_LABEL)
            end
        else
            ui.set_log_title(tr("clear_failed_title"))
            ui.append_log(tostring(message), "err")
            sync_idle_status()
            ui.set_status("err", tr("clear_failed_title"), tr("check_logs"))
        end
    end
    update_rows()
end)

ui.on_delete(function()
    runner.cancel()
    native_loader.release()
    operation = nil
end)

ui.set_status("idle", tr("checking"), VERSION_LABEL)
ui.set_install_row(tr("install_canopus"), false)
ui.set_clear_enabled(false)
ui.set_log_enabled(false)

start_operation("startup", function()
    -- os.execute recovery must finish synchronously while initial pmain is
    -- live. Everything below may yield after the entry script returns.
    checkpoint(tr("read_dev_config"))
    check(select_target(), "Installer profile unavailable")
    check(resources_ready(), "Installer resources unavailable")
    expected_fp = installer_ui.supervisor_fingerprint(target_id, supervisor_resource)
    return "ok"
end)
