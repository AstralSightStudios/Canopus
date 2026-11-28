-- Xiaomi Band 10 (3.1.28, staged loader generation) module installer hook.
-- The framework installer brings up the Supervisor via NSH mw/exec stage1/stage2,
-- but module payload delivery uses the same /dev/canopus CPC2 transport as Band 9:
-- the Supervisor registers the node and answers INSTALL with the 36-byte header.
-- build.prop carries ro.build.version; the receipt's target_id + firmware_sha256
-- bind the artifact to the firmware, so no extra build id is required here.
local ENDPOINT, REPLY_SIZE = "/dev/canopus", 36
local SUPERVISOR_MISSING = "请先运行 Canopus 框架安装表盘"
-- The Supervisor refuses a read shorter than its whole reply; CQD1 is 88 bytes.
local QUERY_DEVICE_SIZE = 36 + 88
local BUILD_PROPERTY = nil
local execute = os.execute
local function getprop(key)
    local temp = "/data/" .. CONFIG.token .. "-installer-prop.tmp"
    local ok = execute("getprop " .. key .. " > " .. temp)
    local value = (ok == true or ok == 0) and read_all(temp)
    if type(os.remove) == "function" then pcall(os.remove, temp) end
    value = type(value) == "string" and value:match("^%s*(.-)%s*$")
    return value ~= "" and value or nil
end
local function fallback_identity()
    if type(execute) ~= "function" then return nil end
    return getprop("ro.build.version"), nil
end
local function prepare_inbox(checkpoint)
    if type(execute) ~= "function" then return end
    checkpoint("准备模块安装目录")
    execute("mkdir /data/canopus")
    execute("mkdir /data/canopus/inbox")
end
local function failure_detail(_, exchange)
    local ok, record = pcall(exchange,
        string.pack("<I4I2I2I2I2I4I4I4I4I4I4", 0x43504332, 36, 1, 2, 0, 36, 9, 0x7FFF, 0, 0, 0),
        QUERY_DEVICE_SIZE)
    if not ok or type(record) ~= "string" or #record ~= QUERY_DEVICE_SIZE
        or u32(record, 0) ~= 0x43504332 then
        return ""
    end
    return " error " .. string.unpack("<i4", record, 36 + 24 + 1)
end
-- If /etc/build.prop is missing or lacks ro.build.version, resolve the target
-- from the Supervisor's own CQD1 identity (target_id "xiaomi-band-10-3.1.28").
local function device_firmware_version(_, exchange)
    local ok, record = pcall(exchange,
        string.pack("<I4I2I2I2I2I4I4I4I4I4I4", 0x43504332, 36, 1, 2, 0, 36, 9, 0x7FFE, 0, 0, 0),
        QUERY_DEVICE_SIZE)
    if not ok or type(record) ~= "string" or #record ~= QUERY_DEVICE_SIZE
        or u32(record, 0) ~= 0x43504332 or u32(record, 28) ~= 5 then
        return nil
    end
    local id = record:sub(36 + 36 + 1, 36 + 36 + 47):match("^[^%z]*") or ""
    return id:match("%-(%d+%.%d+%.%d+)$")
end
