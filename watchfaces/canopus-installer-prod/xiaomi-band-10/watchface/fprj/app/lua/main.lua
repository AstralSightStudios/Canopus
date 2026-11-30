local lvgl = require("lvgl")

local TARGETS = {
  ["3.1.28"] = "xiaomi-band-10-3.1.28",
  ["3.1.33"] = "xiaomi-band-10-3.1.33",
}
local MANAGER_ICON_RESOURCE = SCRIPT_PATH .. "manager_icon.bin"
local MANAGER_ICON_PATH = "/data/canopus/manager_icon.bin"
local DEVICE_PATH = "/dev/canopus"
local MODULE_MIN_SIZE = 512
local MODULE_MAX_SIZE = 262144
local STATUS_SIZE = 384
local CPC2_MAGIC = 0x43504332
local CPC2_HEADER = 36
local CPC2_ABI_MAJOR = 2
local CMD_QUERY_DEVICE = 9
local CMD_INSTALL = 13
local CMD_RESTORE_AFTER_BOOT = 14
local CMD_OPEN_MANAGER = 29
local CMD_PUBLISH_LAUNCHER = 30
local RESULT_COMPLETED = 5
local request_id = 0
local target_id
local profile
local stage1_resource
local stage2_resource
local supervisor_resource
local status
local run_phase = 1
local run_active = false
local run_attempted = false
local clear_armed = false

local function run(command)
    print("[canopus-installer-prod:o66] exec: " .. command)
    local ok = os.execute(command)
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

local native_loader = (function()
local M = {}
local retained_owner -- keep the closed upvalue reachable until NSH exec returns
local function pointer(value)
    local text = tostring(value)
    return tonumber(text:match("0[xX](%x+)$") or text:match(":%s*(%x+)$"), 16)
end
local function crc32(data)
    local crc = 0xffffffff
    for i = 1, #data do
        crc = crc ~ data:byte(i)
        for _ = 1, 8 do crc = (crc >> 1) ~ (0xedb88320 & -(crc & 1)) end
    end
    return (~crc) & 0xffffffff
end
local function retain(value) return function() return value end end
function M.load(profile, stage1_path, stage2_path, supervisor_path, run, read_all, write_all, progress)
    progress = progress or function() end
    local function check(ok, message) if not ok then error(message, 0) end end
    local function work()
        check(type(debug.upvalueid) == "function", "debug.upvalueid unavailable")
        progress("读取第一阶段加载器")
        local stage1 = read_all(stage1_path)
        progress("读取第二阶段加载器")
        local stage2 = read_all(stage2_path)
        progress("读取 Supervisor")
        local supervisor = read_all(supervisor_path)
        for _, item in ipairs({{stage1,"stage1"},{stage2,"stage2"},{supervisor,"supervisor"}}) do
            progress("校验资源：" .. item[2])
            check(type(item[1]) == "string" and #item[1] == profile[item[2] .. "_size"]
                and crc32(item[1]) == profile[item[2] .. "_crc"], item[2] .. " resource mismatch")
        end
        progress("准备安装目录")
        run("mkdir /data/canopus")
        progress("写入第二阶段加载器")
        check(write_all("/data/canopus/stage2.bin", stage2), "stage2 write failed")
        progress("回读校验第二阶段加载器")
        check(read_all("/data/canopus/stage2.bin") == stage2, "stage2 write verification failed")
        progress("写入 Supervisor")
        check(write_all("/data/canopus/supervisor.elf", supervisor), "Supervisor write failed")
        progress("回读校验 Supervisor")
        check(read_all("/data/canopus/supervisor.elf") == supervisor, "Supervisor write verification failed")
        local function read_word(address)
            check(type(address) == "number" and address % 4 == 0, "unaligned memory read")
            local path = "/data/canopus/bootstrap-word.txt"
            check(run(string.format("mw %08x 4 > %s", address, path)), "memory read failed")
            local text = read_all(path, "r") or ""
            local value = text:match("=%s*0[xX](%x+)") or text:match("%-%>%s*0[xX](%x+)")
            value = value and tonumber(value, 16)
            check(value ~= nil and value <= 0xffffffff, "invalid memory read response")
            return value
        end
        local function write_word(address, value)
            check(run(string.format("mw %08x=%08x", address, value)), "memory write failed")
        end
        progress("检查 MPU 权限和可用区域")
        check(read_word(0xe000ed94) == 5, "unexpected MPU control; reboot with stock firmware")
        check(read_word(0xe000edc0) == 0x00447722, "unexpected MPU memory attributes")
        check((read_word(profile.mpu_bitmap) & 0x7f) == 0x0f, "MPU leases already occupied; reboot")
        for index, fingerprint in ipairs(profile.fingerprints) do
            progress(string.format("核对固件指令 %d/%d", index, #profile.fingerprints))
            check(read_word(fingerprint[1]) == fingerprint[2], "firmware instruction fingerprint mismatch")
        end
        progress("核对运行内存范围")
        local heap = read_word(profile.umem_slot)
        check(heap == profile.umem_descriptor, "unexpected Umem heap descriptor")
        local lo, hi = read_word(heap + 0x1c), read_word(heap + 0x20)
        check(lo >= 0x3c000000 and hi > lo and hi <= 0x3d000000, "unexpected PSRAM heap bounds")
        local function owned_range(p, n)
            return type(p) == "number" and p % 4 == 0 and p > lo and p + n <= hi
        end
        -- A fresh, non-interned long string. The only patched bytes are the
        -- result word and stage1's mailbox parameter, both in its own payload.
        progress("准备加载器内存与参数")
        retained_owner = retain(string.pack("<I4", 0x7ffffffe) .. string.rep("\0", 28) .. stage1 .. string.rep("\0", 32))
        local upvalue = pointer(debug.upvalueid(retained_owner, 1))
        check(owned_range(upvalue, 32), "upvalue is outside Umem")
        local value = read_word(upvalue + 8)
        check(value == upvalue + 16 and (read_word(value + 8) & 0xff) == 0x54, "unexpected closed long-string upvalue layout")
        local object = read_word(value)
        local length = #retained_owner()
        check(owned_range(object, length + 17), "string is outside Umem")
        check((read_word(object + 4) & 0xff) == 0x14 and read_word(object + 12) == length,
            "unexpected TString layout")
        local mailbox, code = object + 16, object + 48
        check(read_word(mailbox) == 0x7ffffffe and read_word(code) == string.unpack("<I4", stage1), "owned payload mismatch")
        write_word(code + 4, mailbox)
        check(read_word(code + 4) == mailbox, "mailbox parameter write failed")
        -- The privileged default map exposes the PSRAM instruction alias
        local executable = code - 0x20000000
        progress("同步缓存并启动原生加载器\n此步骤完成前请保持页面打开")
        check((read_word(0x07ffa000) & 1) == 1 and (read_word(0x07ffc000) & 1) == 1, "unexpected BES cache state")
        -- Fixed leaf entries in this exact firmware establish their own
        -- arguments: D clean-all; then the already-enabled I cache's
        -- clean/invalidate-all branch. Avoid mw on cache command ports:
        -- cmd_mw reads those ports before and after every write.
        check(run(string.format("exec 0x%08x", profile.cache_d_clean)), "data-cache clean failed")
        check(run(string.format("exec 0x%08x", profile.cache_barrier)), "cache clean barrier failed")
        check(run(string.format("exec 0x%08x", profile.cache_i_invalidate)), "instruction-cache invalidation failed")
        check(run(string.format("exec 0x%08x", profile.cache_barrier)), "instruction-cache barrier failed")
        -- Run command status is not the native return code; read the owned
        -- mailbox after exec, even if NSH returns a command error.
        local command_ok = run(string.format("exec 0x%08x > /data/canopus/bootstrap-exec.txt", executable | 1))
        progress("读取原生加载结果")
        local result = read_word(mailbox)
        if result >= 0x80000000 then result = result - 0x100000000 end
        progress("保存加载诊断结果")
        write_all("/data/canopus/bootstrap-result.txt", string.format("target=%s\nresult=%d\nexec_ok=%s\n", profile.target_id, result, tostring(command_ok)))
        progress("确认原生加载结果")
        check(result == 0, "native loader rc=" .. result)
        check(command_ok, "NSH exec did not complete successfully")
        return true
    end
    local ok, result = pcall(work)
    retained_owner = nil -- exec is synchronous; no native callback retains it
    if ok and result == true then return true end
    return false, tostring(result)
end
M.crc32 = crc32
-- Called only after cancelling a suspended UI task; synchronous exec cannot
-- overlap a Lua UI callback, so no native call can still use this owner.
function M.release() retained_owner = nil end
return M

end)()

local function load_profile(selected_target)
    local source = read_all(SCRIPT_PATH .. "canopus_loader_profile-" .. selected_target .. ".bin")
    if type(source) ~= "string" then return nil end
    local chunk = load(source)
    if not chunk then return nil end
    local ok, value = pcall(chunk)
    if not ok or type(value) ~= "table" or value.target_id ~= selected_target
        or value.loader_family ~= "lua-owned-stage1-stage2" then return nil end
    return value
end

local selection_error
local function select_target()
    local output = "/data/canopus-installer-firmware-version.tmp"
    if not run("getprop 'ro.build.version' > '" .. output .. "'") then
        selection_error = "无法读取固件版本"
        return false
    end
    local version = read_all(output, "r")
    if type(os.remove) == "function" then os.remove(output) end
    version = type(version) == "string" and version:match("^%s*(.-)%s*$") or nil
    local selected = version and TARGETS[version]
    if not selected then
        selection_error = "不支持的固件版本：" .. tostring(version or "未知")
        return false
    end
    local loaded_profile = load_profile(selected)
    if not loaded_profile then
        selection_error = "缺少匹配的安装资源：" .. version
        return false
    end
    target_id = selected
    profile = loaded_profile
    stage1_resource = SCRIPT_PATH .. "canopus_stage1-" .. target_id .. ".bin"
    stage2_resource = SCRIPT_PATH .. "canopus_stage2-" .. target_id .. ".bin"
    supervisor_resource = SCRIPT_PATH .. "canopus_supervisor-" .. target_id .. ".bin"
    return true
end

local function verify_module_file(path)
    if type(io) ~= "table" or type(io.open) ~= "function" then
        return false, "io.open 不可用"
    end
    local file = io.open(path, "rb")
    if not file then return false, "缺少匹配的 Band10 安装服务" end
    local header = file:read(20)
    local size = file:seek("end")
    file:close()
    if type(header) ~= "string" or #header ~= 20
        or header:sub(1, 4) ~= "\127ELF"
        or header:byte(5) ~= 1 or header:byte(6) ~= 1
        or header:byte(7) ~= 1 then
        return false, "资源不是 ELF32 小端格式"
    end
    local elf_type = header:byte(17) + header:byte(18) * 0x100
    local machine = header:byte(19) + header:byte(20) * 0x100
    if elf_type ~= 1 or machine ~= 40 then
        return false, "资源不是 ARM 可重定位 ELF"
    end
    if type(size) ~= "number" or size < MODULE_MIN_SIZE
        or size > MODULE_MAX_SIZE then
        return false, "安装服务资源大小异常"
    end
    return true
end

local function resources_ready()
    if type(profile) ~= "table" then return false end
    for _, item in ipairs({
        { stage1_resource, "r" },
        { stage2_resource, "rb" },
        { supervisor_resource, "rb" },
    }) do
        local file = io.open(item[1], item[2])
        if not file then return false end
        file:close()
    end
    return verify_module_file(supervisor_resource)
end

local function supervisor_present()
    local file = io.open(DEVICE_PATH, "rb")
    if not file then return false end
    file:close()
    return true
end

local function load_supervisor()
    return native_loader.load(profile, stage1_resource, stage2_resource,
        supervisor_resource, run, read_all, write_all)
end

local function stage_manager_icon()
    local content = read_all(MANAGER_ICON_RESOURCE, "rb")
    if type(content) ~= "string" or #content < 13
        or content:byte(1) ~= 0x19 then
        return false, "管理器图标缺失或无效"
    end
    local width = content:byte(5) + content:byte(6) * 0x100
    local height = content:byte(7) + content:byte(8) * 0x100
    if width < 1 or height < 1 or #content ~= 12 + width * height * 4 then
        return false, "管理器图标大小不符"
    end
    local output = io.open(MANAGER_ICON_PATH, "wb")
    if not output then
        if not run("mkdir /data/canopus") then
            return false, "无法创建 /data/canopus"
        end
        output = io.open(MANAGER_ICON_PATH, "wb")
    end
    if not output then return false, "无法写入管理器图标" end
    local write_ok, write_result = pcall(output.write, output, content)
    local close_ok, close_result = pcall(output.close, output)
    if not write_ok or write_result == nil or not close_ok or close_result == nil then
        return false, "管理器图标写入失败"
    end
    if read_all(MANAGER_ICON_PATH, "rb") ~= content then
        return false, "管理器图标回读不一致"
    end
    return true
end

local function bytes_to_words(content)
    if type(content) ~= "string" or #content ~= STATUS_SIZE then return nil end
    local words = {}
    for offset = 1, STATUS_SIZE, 4 do
        local a, b, c, d = content:byte(offset, offset + 3)
        words[#words + 1] = a + b * 0x100 + c * 0x10000 + d * 0x1000000
    end
    return words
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
    local file = io.open(DEVICE_PATH, "wb")
    if not file then return nil, "无法打开 /dev/canopus" end
    local write_ok, write_result, write_error = pcall(file.write, file, request)
    pcall(file.close, file)
    if not write_ok then return nil, "write: " .. tostring(write_error) end
    if write_result == nil then
        return nil, "write: " .. tostring(write_error or "rejected")
    end
    file = io.open(DEVICE_PATH, "rb")
    if not file then return nil, "无法打开 /dev/canopus" end
    local reply = file:read(reply_size)
    file:close()
    if type(reply) ~= "string" or #reply ~= reply_size
        or u32le(reply, 0) ~= CPC2_MAGIC or u32le(reply, 16) ~= command
        or u32le(reply, 20) ~= request_id then
        return nil, string.format("安装服务响应不符（预期 %d，实际 %s）",
            reply_size, type(reply) == "string" and #reply or type(reply))
    end
    return reply
end

local function device_error()
    local reply = exchange(CMD_QUERY_DEVICE, nil, CPC2_HEADER + 88) -- CQD1 payload: 88 bytes
    return reply and signed32(u32le(reply, CPC2_HEADER + 24)) or 0
end

local ERROR_HINTS = {
    [-21] = "内存不足：模块镜像过大，请缩小模块体积",
    [-22] = "模块启动失败，已自动回退到上一版本",
    [-25] = "模块连续崩溃，已被安全隔离并停用",
    [-11] = "注册表数据异常，已自动保护",
    [-6]  = "模块加载失败，请检查模块与设备固件是否兼容",
}

local function execute_step(command, arg0)
    local reply, message = exchange(command,
        command == CMD_INSTALL and string.pack("<I4", arg0 or 0) or nil, CPC2_HEADER)
    if not reply then return false, message end
    local result = u32le(reply, 28)
    if result ~= RESULT_COMPLETED then
        local err = device_error()
        local hint = ERROR_HINTS[err]
        return false, string.format("result=%d error=%d%s", result, err, hint and ("\n" .. hint) or "")
    end
    return true
end

-- Manager first, then restored modules, then module pages and launcher entries.
local steps = {
    { command = CMD_INSTALL, arg0 = 0,
      progress = "正在注册管理器…" },
    { command = CMD_INSTALL, arg0 = 2,
      progress = "正在发布应用入口…" },
    { command = CMD_RESTORE_AFTER_BOOT, arg0 = 0,
      progress = "正在加载已启用模块…" },
    { command = CMD_INSTALL, arg0 = 1,
      progress = "正在注册模块应用…" },
    { command = CMD_INSTALL, arg0 = 2,
      progress = "正在更新应用列表…" },
}

local function set_status(text, color)
    status:set { text = tostring(text), text_color = color or '#bfd9ff' }
end

local function finish_run(success, message)
    run_active = false
    set_status(message, success and '#8ff0a4' or '#ff9a9a')
end

local function run_all_steps()
    run_active = true
    for index, step in ipairs(steps) do
        run_phase = index
        set_status(step.progress)
        local ok, message = execute_step(step.command, step.arg0)
        if not ok then
            finish_run(false, "安装失败：" .. tostring(message)
                .. "\n请重启手环后重试。")
            return false
        end
    end
    run_phase = #steps + 1
    finish_run(true, "安装完成，可从应用列表打开管理器")
    return true
end

local rootbase = lvgl.Object(nil, {
    w = lvgl.HOR_RES(),
    h = lvgl.VER_RES(),
    bg_color = 0,
    bg_opa = lvgl.OPA(100),
    border_width = 0,
})
rootbase:clear_flag(lvgl.FLAG.SCROLLABLE)
if lvgl.FLAG.EVENT_BUBBLE then rootbase:add_flag(lvgl.FLAG.EVENT_BUBBLE) end

local root = lvgl.Object(rootbase, {
    outline_width = 0,
    border_width = 0,
    pad_all = 0,
    bg_opa = 0,
    bg_color = 0,
    align = lvgl.ALIGN.CENTER,
    w = lvgl.HOR_RES(),
    h = lvgl.VER_RES(),
    pad_row = 28,
    flex = {
        flex_direction = "column",
        flex_wrap = "nowrap",
        justify_content = "center",
        align_items = "center",
        align_content = "center",
    },
})
root:clear_flag(lvgl.FLAG.SCROLLABLE)
if lvgl.FLAG.EVENT_BUBBLE then root:add_flag(lvgl.FLAG.EVENT_BUBBLE) end

local title = lvgl.Label(root, {
    text_font = lvgl.Font("MiSans-Regular", 20),
    text = "Canopus 安装器",
    text_color = '#eee',
    w = 196,
    h = 40,
    align = lvgl.ALIGN.CENTER,
})
if lvgl.FLAG.EVENT_BUBBLE then title:add_flag(lvgl.FLAG.EVENT_BUBBLE) end

status = lvgl.Label(root, {
    text_font = lvgl.Font("MiSans-Regular", 14),
    text = "正在准备安装器…",
    text_color = '#bfd9ff',
    bg_color = 0,
    bg_opa = 0,
    pad_all = 4,
    w = 196,
    h = 208,
})
if lvgl.FLAG.EVENT_BUBBLE then status:add_flag(lvgl.FLAG.EVENT_BUBBLE) end

local resources_available = select_target() and resources_ready()
if not resources_available then
    set_status(selection_error or "安装资源不可用", '#ff9a9a')
    return
end

local function make_button(text, color, on_clicked)
    local button = lvgl.Object(root, {
        w = 184,
        h = 52,
        bg_color = color,
        bg_opa = lvgl.OPA(100),
    })
    button:clear_flag(lvgl.FLAG.SCROLLABLE)
    button:add_flag(lvgl.FLAG.CLICKABLE)
    if lvgl.FLAG.EVENT_BUBBLE then button:add_flag(lvgl.FLAG.EVENT_BUBBLE) end
    lvgl.Label(button, {
        text_font = lvgl.Font("MiSans-Regular", 18),
        text = text,
        text_color = '#eee',
        align = lvgl.ALIGN.CENTER,
    })
    button:onevent(lvgl.EVENT.CLICKED, function(obj, code)
        local ok, message = pcall(on_clicked)
        if not ok then set_status("发生错误：" .. tostring(message), '#ff9a9a') end
    end)
    return button
end

local function run_installer()
    clear_armed = false
    if run_attempted then
        -- Reopen the resident Manager after its previous page has finished
        if supervisor_present() then
            local opened, open_error = execute_step(CMD_OPEN_MANAGER, 0)
            set_status(opened and "已打开管理器"
                or ("打开管理器失败：" .. tostring(open_error)),
                opened and '#8ff0a4' or '#ff9a9a')
        else
            set_status("请重启手环后重新安装")
        end
        return
    end
    run_attempted = true
    local valid, validation_error = verify_module_file(supervisor_resource)
    if not valid then
        set_status("加载失败：" .. tostring(validation_error), '#ff9a9a')
        return
    end
    if supervisor_present() then
        local opened, open_error = execute_step(CMD_OPEN_MANAGER, 0)
        set_status(opened and "已打开管理器"
            or ("打开管理器失败：" .. tostring(open_error)),
            opened and '#8ff0a4' or '#ff9a9a')
        return
    end
    set_status("正在加载安装服务…")
    do
        local loaded, load_error = load_supervisor()
        if not loaded or not supervisor_present() then
            set_status("加载失败：" .. tostring(load_error or "未创建 /dev/canopus")
                .. "\n请重启手环后重试。", '#ff9a9a')
            return
        end
    end
    local icon_ok, icon_error = stage_manager_icon()
    if not icon_ok then
        set_status("安装失败：" .. tostring(icon_error), '#ff9a9a')
        return
    end
    run_phase = 1
    set_status("安装服务已就绪，正在安装…")
    run_all_steps()
end

make_button("Run", '#14508a', run_installer)

make_button("Clear Env", '#8a1f14', function()
    if run_active then
        clear_armed = false
        set_status("正在安装，请完成后再清理")
        return
    end
    if not clear_armed then
        clear_armed = true
        set_status("再次点击以确认清理环境\n将删除 Canopus 模块和设置", '#ffd27a')
        return
    end
    clear_armed = false
    if run("rm -r /data/canopus") then
        set_status("环境已清理\n请重启手环后重新安装", '#8ff0a4')
    else
        set_status("清理环境失败，请重启后重试", '#ff9a9a')
    end
end)

-- Publish launcher entries once the stock app list exists
if type(lvgl.Timer) == "function" then
    lvgl.Timer {
        period = 1500,
        repeat_count = -1,
        cb = function()
            if not run_active and supervisor_present() then
                pcall(exchange, CMD_PUBLISH_LAUNCHER, nil, CPC2_HEADER)
            end
        end,
    }
end

set_status("环境就绪\n固件版本：" .. target_id:match("(%d+%.%d+%.%d+)$")
    .. "\n点击「Run」继续")
