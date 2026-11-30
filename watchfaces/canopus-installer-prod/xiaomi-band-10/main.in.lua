local lvgl = require("lvgl")

local TARGETS = @CANOPUS_TARGETS@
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

-- @CANOPUS_OWNED_LOADER@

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
