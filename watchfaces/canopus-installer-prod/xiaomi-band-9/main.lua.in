-- Production Canopus installer for Xiaomi Band 9 (192x490, LuaLVGL v8).
--
-- Run performs, in order:
--   NSH mw/exec stage-1 -> stage-2 -> Supervisor constructor
--   -> apply restored boot intents -> INSTALL 0 -> 1 -> 2.
-- Loading happens only after the explicit Run click. After the Supervisor is
-- available, the fixed registration sequence is issued directly from that click;
-- this page has no external scheduling dependency.

local lvgl = require("lvgl")

local TARGET_ID = "xiaomi-band-9-3.1.35"
-- Runtime token this build binds to (3.1.35 OTA still reports 3.1.32).
local EXPECTED_VERSION = "3.1.35"
local VERSION_LABEL = "v0.3.35-1"
-- Diagnostic only: set true in a test package to run without touch input.
local AUTORUN = false
local MANAGER_ICON_RESOURCE = SCRIPT_PATH .. "manager_icon.bin"
local MANAGER_ICON_PATH = "/data/canopus/manager_icon.bin"
local STAGE2_PATH = "/data/canopus/stage2.bin"
local SUPERVISOR_PATH = "/data/canopus/supervisor.elf"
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
local RESULT_COMPLETED = 5
local request_id = 0
local STAGE0_ENTRY_MARKER = 0xA5A5A5A5
local STAGE0_ENTRY_PROBE_MARKER = 0x5A5A5A5A
local STAGE1_RESULT_SENTINEL = 0x7FFFFFFE
local STAGE1_ENTRY_MARKER = 0xA1A1A1A1
local STAGE0_DIAGNOSTIC = "stage-fixed-continuation-v1"

local target_id
local profile
local stage1_resource
local stage2_resource
local supervisor_resource
-- The shared UI object; set_status below runs before it exists.
local ui
local run_phase = 1
local run_active = false
local primary_mode = "install"   -- install | open | update_ready | reboot_update | reboot | disabled
local operation = nil            -- "run" | "clear" while busy
local module_warning = nil
local run_attempted = false
local clear_armed = false
local expected_fp = nil
local LOADED_SUPERVISOR_ID_PATH = "/data/canopus/loaded_supervisor.id"

local function run(command)
    print("[canopus-installer-prod:band9] exec: " .. command)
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

local function build_prop_value(key)
    local content = read_all("/etc/build.prop", "r")
    if type(content) ~= "string" then return nil end
    for line in (content .. "\n"):gmatch("([^\n]*)\n") do
        local k, v = line:gsub("\r$", ""):match("^([^=]+)=(.*)$")
        if k == key then return v end
    end
    return nil
end

local function write_all(path, content)
    local file = io.open(path, "wb")
    if not file then return false end
    local write_ok, write_result = pcall(file.write, file, content)
    local close_ok, close_result = pcall(file.close, file)
    return write_ok and write_result ~= nil and close_ok and close_result ~= nil
end

local function file_exists(path)
    if type(io) ~= "table" or type(io.open) ~= "function" then return false end
    local file = io.open(path, "rb")
    if not file then return false end
    file:close()
    return true
end

local function trim_text(value)
    if type(value) ~= "string" then return nil end
    local trimmed = value:match("^%s*(.-)%s*$")
    if not trimmed or trimmed == "" then return nil end
    return trimmed
end

local function supervisor_fingerprint(tid, path)
    if type(tid) ~= "string" or type(path) ~= "string" then return nil end
    local file = io.open(path, "rb")
    if not file then return nil end
    local byte = string.byte
    local s1, s2, size = 1, 0, 0
    while true do
        local chunk = file:read(1024)
        if type(chunk) ~= "string" or #chunk == 0 then break end
        local n = #chunk
        size = size + n
        for i = 1, n do
            s1 = s1 + byte(chunk, i)
            s2 = s2 + s1
        end
        s1 = s1 % 65521
        s2 = s2 % 65521
    end
    file:close()
    if size <= 0 then return nil end
    return string.format("%s:%d:%04x%04x", tid, size, s2, s1)
end

local function check_runtime_state(present, fp)
    local loaded = trim_text(read_all(LOADED_SUPERVISOR_ID_PATH, "rb"))
    if present then
        if not fp or loaded == fp then return "running" end
        return "update_reboot"
    end
    if fp and loaded and loaded ~= fp then return "update_ready" end
    if not loaded and (file_exists("/data/canopus/registry.bin")
        or file_exists("/data/canopus/manager_icon.bin")) then
        return "update_ready"
    end
    return "not_installed"
end

local function mpu_rbar_attr(access_attr)
    if access_attr == 0 then return 0x02 end
    if access_attr == 1 or access_attr == 2 then return 0x06 end
    if access_attr == 3 then return 0x03 end
    if access_attr == 4 then return 0x07 end
    return nil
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
        or (value.loader_family ~= "nsh-mw-stage1-stage2" and value.loader_family ~= "staged-kmem-mpu") then
        return nil
    end
    for _, key in ipairs({
        "memalign", "free", "kmem_malloc", "kmem_free", "mpu_alloc", "mpu_configure", "mpu_release",
        "mpu_sync", "mpu_rnr", "mpu_rbar", "mpu_rlar", "mpu_region_count",
        "exec_access_attr", "exec_mem_attr", "rw_access_attr", "cave",
        "cave_result", "stage0_size", "stage0_region", "stage0_exec_size",
    }) do
        if type(value[key]) ~= "number" then return nil end
    end
    if (value.exec_access_attr ~= 1 and value.exec_access_attr ~= 2)
        or value.rw_access_attr ~= 0
        or value.exec_mem_attr < 0 or value.exec_mem_attr > 7
        or value.exec_mem_attr ~= math.floor(value.exec_mem_attr)
        or type(value.cave_original) ~= "table"
        or #value.cave_original ~= 8 then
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
    return true
end

local function verify_module_file(path)
    if type(io) ~= "table" or type(io.open) ~= "function" then
        return false, "io.open unavailable"
    end
    local file = io.open(path, "rb")
    if not file then return false, "missing exact Band 9 Supervisor" end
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

local function shell_word(address)
    local output = "/data/canopus/bootstrap-word.txt"
    if not run(string.format("mw %08x 4 > %s", address, output)) then return nil end
    local text = read_all(output, "r")
    if type(text) ~= "string" then return nil end
    local value = text:match("=%s*0[xX]([0-9a-fA-F]+)")
        or text:match("%-%>%s*0[xX]([0-9a-fA-F]+)")
    return value and tonumber(value, 16) or nil
end

local function run_sequence(commands, separator)
    return run(table.concat(commands, separator or "; "))
end

local function check_cave()
    if profile.cave_original_known == false then return true end
    for index, expected in ipairs(profile.cave_original) do
        if shell_word(profile.cave + (index - 1) * 4) ~= expected then
            return false
        end
    end
    return true
end

local function write_words(address, words)
    for index, value in ipairs(words) do
        if not run(string.format("mw %08x=%08x",
            address + (index - 1) * 4, value)) then
            return false
        end
    end
    return true
end

local function restore_cave()
    if profile.cave_original_known == false then return true end
    return write_words(profile.cave, profile.cave_original)
end

local function mpu_rlar_attr(mem_attr)
    return (mem_attr * 2) % 16 + 1
end

local function stage0_mpu_values()
    local limit = profile.cave + profile.stage0_exec_size - 32
    -- Publish writable while the old RLAR can still cover a live task stack, then
    -- narrow to RX only after the new limit confines the region to the mailbox.
    return profile.cave + mpu_rbar_attr(profile.rw_access_attr),
        profile.cave + mpu_rbar_attr(profile.exec_access_attr),
        limit + mpu_rlar_attr(profile.exec_mem_attr)
end

local function mpu_sync_command()
    return string.format("exec 0x%08x", profile.mpu_sync)
end

-- A cave exec that never returns skips the release queued behind it, leaving
-- stage-0's region armed read-only for the rest of the boot (this firmware does
-- not reprogram the MPU per task); the next cave write then faults at the cave
-- base with MemManage on 3.1.32/3.1.190.
local function stage0_mpu_release()
    return run_sequence({
        string.format("mw %08x=%08x", profile.mpu_rnr,
            profile.stage0_region),
        string.format("mw %08x=00000000", profile.mpu_rlar),
        mpu_sync_command(),
    })
end

local function stage0_exec_with_mpu(address, prefix, keep_region, postfix)
    local writable_rbar, executable_rbar, rlar = stage0_mpu_values()
    local commands = {}
    if prefix then
        for _, command in ipairs(prefix) do
            commands[#commands + 1] = command
        end
    end
    commands[#commands + 1] = string.format("mw %08x=%08x", profile.mpu_rnr,
        profile.stage0_region)
    commands[#commands + 1] = string.format("mw %08x=%08x",
        profile.mpu_rbar, writable_rbar)
    commands[#commands + 1] = string.format("mw %08x=%08x", profile.mpu_rlar, rlar)
    commands[#commands + 1] = string.format("mw %08x=%08x",
        profile.mpu_rbar, executable_rbar)
    commands[#commands + 1] = mpu_sync_command()
    commands[#commands + 1] = string.format("exec 0x%08x", profile.cave + 1)
    if address then
        commands[#commands + 1] = string.format("mw %08x=%08x", profile.mpu_rnr,
            profile.stage0_region)
        commands[#commands + 1] = string.format("mw %08x=00000000", profile.mpu_rlar)
        commands[#commands + 1] = mpu_sync_command()
        commands[#commands + 1] = string.format("exec 0x%08x", address)
        if postfix then
            for _, command in ipairs(postfix) do
                commands[#commands + 1] = command
            end
        end
    elseif not keep_region then
        commands[#commands + 1] = string.format("mw %08x=%08x", profile.mpu_rnr,
            profile.stage0_region)
        commands[#commands + 1] = string.format("mw %08x=00000000", profile.mpu_rlar)
        commands[#commands + 1] = mpu_sync_command()
    end
    return run(table.concat(commands, "; ")), nil
end

local function execute_stage0_trampoline()
    local exec_ok, mpu_error = stage0_exec_with_mpu(nil, nil, false)
    if mpu_error then return nil, mpu_error end
    local result = shell_word(profile.cave_result)
    if result == nil then return nil, "stage-0 result read failed" end
    if result == profile.cave_result and not exec_ok then
        return nil, "stage-0 exec parser rejected target ["
            .. STAGE0_DIAGNOSTIC .. "]"
    end
    return result
end

local function call_mailbox(callable, r0, r1)
    local probe = {
        -- bx lr: the probe only has to prove the cave executes. Branching
        -- into exec_handler+0x45 lands mid-function and the epilogue pops a
        -- synthetic frame (UsageFault on 3.1.32/3.1.190).
        0x49034802, 0x4A036008, 0xBF004770,
        STAGE0_ENTRY_PROBE_MARKER, profile.cave_result, profile.exec_handler + 0x45,
    }
    local trampoline = {
        0x8F4FF3BF, 0x8F6FF3BF,
        0x49064805, 0x4B074A06, 0x4B076013, 0x4A044798,
        0x4B066010, 0xBF004718,
        r0, r1, profile.cave_result, STAGE0_ENTRY_MARKER, callable,
        profile.exec_handler + 0x45,
    }
    if not check_cave() then return nil, "stage-0 preflight mismatch" end
    if not run(string.format("mw %08x=%08x", profile.cave_result,
        profile.cave_result)) then
        return nil, "stage-0 result sentinel write failed"
    end
    stage0_mpu_release()
    if not write_words(profile.cave, probe) then
        restore_cave()
        return nil, "stage-0 entry probe write failed"
    end
    local probe_result, probe_error = execute_stage0_trampoline()
    if probe_error then
        restore_cave()
        return nil, probe_error
    end
    if probe_result == profile.cave_result then
        restore_cave()
        return nil, "stage-0 entry probe returned sentinel ["
            .. STAGE0_DIAGNOSTIC .. "]"
    end
    if probe_result ~= STAGE0_ENTRY_PROBE_MARKER then
        restore_cave()
        return nil, string.format("stage-0 entry probe result=0x%08x ["
            .. STAGE0_DIAGNOSTIC .. "]", probe_result)
    end
    if not run(string.format("mw %08x=%08x", profile.cave_result,
        profile.cave_result)) then
        restore_cave()
        return nil, "stage-0 result sentinel write failed"
    end
    stage0_mpu_release()
    if not write_words(profile.cave, trampoline) then
        restore_cave()
        return nil, "stage-0 mailbox write failed"
    end
    local result, callback_error = execute_stage0_trampoline()
    if callback_error then
        restore_cave()
        return nil, callback_error
    end
    if not restore_cave() or not check_cave() then
        return nil, "stage-0 mailbox restore failed"
    end
    if result == nil then return nil, "stage-0 result read failed" end
    if result == profile.cave_result then
        return nil, "stage-0 callback returned result sentinel ["
            .. STAGE0_DIAGNOSTIC .. "]"
    end
    if result == STAGE0_ENTRY_MARKER then
        return nil, "stage-0 callback did not return ["
            .. STAGE0_DIAGNOSTIC .. "]"
    end
    return result
end

local function barrier_and_exec(address, region, rbar, rlar)
    local trampoline = {
        0x8F4FF3BF, 0x8F6FF3BF, 0x47702001, 0, 0, 0, 0, 0,
    }
    if not check_cave() then return false end
    if not run(string.format("mw %08x=%08x", profile.cave_result,
        STAGE1_RESULT_SENTINEL)) then
        return false
    end
    stage0_mpu_release()
    if not write_words(profile.cave, trampoline) then
        restore_cave()
        return false
    end
    local commands = {
        string.format("mw %08x=%08x", profile.mpu_rnr, region),
        string.format("mw %08x=%08x", profile.mpu_rbar,
            address + mpu_rbar_attr(profile.rw_access_attr)),
        string.format("mw %08x=%08x", profile.mpu_rlar, rlar),
        string.format("mw %08x=%08x", profile.mpu_rbar, rbar),
    }
    local release_stage1 = {
        string.format("mw %08x=%08x", profile.mpu_rnr, region),
        string.format("mw %08x=00000000", profile.mpu_rlar),
        mpu_sync_command(),
    }
    local stage0_ok, stage0_error = stage0_exec_with_mpu(
        address + 1, commands, false, release_stage1)
    if stage0_error then
        stage0_mpu_release()
        restore_cave()
        return false
    end
    if not restore_cave() or not check_cave() then
        return false, nil, "stage-0 workspace restore failed"
    end
    local result = shell_word(profile.cave_result)
    if result == nil then
        return false, nil, "stage-1 result read failed"
    end
    if result == STAGE1_RESULT_SENTINEL then
        return false, nil, stage0_ok and "stage-1 entry was not observed"
            or "stage-1 command failed before entry"
    end
    if result == STAGE1_ENTRY_MARKER then
        return false, nil, "stage-1 entered but did not return"
    end
    if result >= 0x80000000 then result = result - 0x100000000 end
    return true, result
end

local function stage_result_error(result)
    if result <= -65536 and result >= -(65536 + 4095) then
        return string.format(
            "Supervisor /dev/canopus open verification failed errno=%d",
            -result - 65536)
    end
    if result <= -73728 and result >= -(73728 + 4095) then
        return string.format("Supervisor inode_reserve failed errno=%d",
            -result - 73728)
    end
    local errors = {
        [-3] = "Supervisor ELF buffer allocation failed",
        [-4] = "cannot open staged Supervisor ELF",
        [-5] = "cannot read staged Supervisor ELF",
        [-6] = "Supervisor ELF scratch allocation failed",
        [-10] = "stage-2 image allocation failed",
        [-11] = "cannot open staged stage-2 image",
        [-12] = "cannot read staged stage-2 image",
        [-13] = "stage-2 MPU region unavailable",
        [-14] = "stage-2 MPU configuration failed",
        [-101] = "Supervisor ELF is invalid",
        [-102] = "Supervisor ELF feature is unsupported",
        [-103] = "Supervisor runtime image allocation failed",
        [-104] = "Supervisor ELF relocation failed",
        [-105] = "Supervisor MPU finalization failed",
        [-106] = "Supervisor constructor table failed",
        [-200] = "Supervisor constructor was not observed",
        [-201] = "Supervisor firmware identity rejected",
        [-202] = "Supervisor initialization failed",
        [-203] = "Supervisor register-device hook is missing",
        [-204] = "Supervisor /dev/canopus registration failed",
    }
    return errors[result] or string.format("stage loader rc=%d", result)
end

local function release_allocation(address, free_callable)
    return call_mailbox(free_callable or profile.kmem_free, address, 0) ~= nil
end

local function release_region(region)
    if not run_sequence({
        string.format("mw %08x=%08x", profile.mpu_rnr, region),
        string.format("mw %08x=00000000", profile.mpu_rlar),
        mpu_sync_command(),
    }) then
        return false
    end
    return call_mailbox(profile.mpu_release, region, 0) ~= nil
end

local function cleanup_stage1(address, region)
    if not release_region(region) then return false end
    return release_allocation(address, profile.kmem_free)
end

-- Targets that expose the runtime MPU lease bitmap pick a free region for
-- stage 0 and reserve it while stage 1 allocates its own lease, so the two can
-- never collide. The original bitmap is restored after cleanup.
local stage0_bitmap_original
local function reserve_stage0_region()
    if type(profile.mpu_bitmap) ~= "number" then return true end
    local bitmap = shell_word(profile.mpu_bitmap)
    if type(bitmap) ~= "number" then return false, "MPU bitmap read failed" end
    for region = 0, profile.mpu_region_count - 1 do
        if (bitmap & (1 << region)) == 0 then
            profile.stage0_region = region
            stage0_bitmap_original = bitmap
            if not run(string.format("mw %08x=%08x", profile.mpu_bitmap,
                bitmap | (1 << region))) then
                return false, "MPU bitmap reservation failed"
            end
            return true
        end
    end
    return false, "no free MPU region"
end
local function release_stage0_region()
    if type(stage0_bitmap_original) ~= "number" then return true end
    local ok = run(string.format("mw %08x=%08x", profile.mpu_bitmap,
        stage0_bitmap_original))
    stage0_bitmap_original = nil
    return ok
end

-- Cave entry mode: stage 1 is written into the MPU-mapped cave and executed
-- directly. Stage 1 performs the Kmem/MPU/stage-2 work in C, so this path does
-- not depend on the firmware exec handler's Lua continuation ABI.
local function load_supervisor_cave()
    local stage1_source = read_all(stage1_resource, "r")
    local stage2 = read_all(stage2_resource, "rb")
    local supervisor = read_all(supervisor_resource, "rb")
    if type(stage1_source) ~= "string" or type(stage2) ~= "string"
        or type(supervisor) ~= "string" then
        return false, "missing Band 9 bootstrap resources"
    end
    local compiler = loadstring or load
    if type(compiler) ~= "function" then return false, "Lua compiler unavailable" end
    local compiled, chunk, compile_error = pcall(compiler, stage1_source)
    if not compiled then return false, tostring(chunk) end
    if type(chunk) ~= "function" then return false, tostring(compile_error) end
    local loaded, payload = pcall(chunk)
    if not loaded then return false, tostring(payload) end
    if type(payload) ~= "table" or type(payload.words) ~= "table"
        or type(payload.size) ~= "number" or payload.size > 0xE00 then
        return false, "invalid Band 9 stage-1 table"
    end
    run("mkdir /data/canopus")
    if not write_all(STAGE2_PATH, stage2) then
        return false, "cannot stage Band 9 stage-2"
    end
    if not write_all(SUPERVISOR_PATH, supervisor) then
        return false, "cannot stage Band 9 Supervisor"
    end
    if not check_cave() then return false, "stage-0 preflight mismatch" end
    local reserved, reserve_error = reserve_stage0_region()
    if not reserved then return false, reserve_error end
    local stage1_address = profile.cave + 0x100
    stage0_mpu_release()
    if not write_words(stage1_address, payload.words) then
        release_stage0_region()
        return false, "stage-1 cave write failed"
    end
    -- Preserve the NSH exec caller's LR across blx; the old tail's
    -- bx lr reused the blx return address and looped in the cave.
    local trampoline = {
        0x4803B510, 0x47984B03, 0x60104A01, 0xBF00BD10,
        profile.cave_result, stage1_address + 1,
    }
    stage0_mpu_release()
    if not write_words(profile.cave, trampoline) then
        release_stage0_region()
        return false, "stage-0 trampoline write failed"
    end
    local exec_ok = stage0_exec_with_mpu(nil, nil, false)
    release_stage0_region()
    local result = shell_word(profile.cave_result)
    if result == nil then return false, "stage-1 result read failed" end
    if result >= 0x80000000 then result = result - 0x100000000 end
    if not exec_ok and result == profile.cave_result then
        return false, "stage-0 exec parser rejected target"
    end
    if result ~= 0 then return false, stage_result_error(result) end
    return true
end

local function load_supervisor()
    if profile.entry_mode == "cave" then return load_supervisor_cave() end
    local stage1_source = read_all(stage1_resource, "r")
    local stage2 = read_all(stage2_resource, "rb")
    local supervisor = read_all(supervisor_resource, "rb")
    if type(stage1_source) ~= "string" or type(stage2) ~= "string"
        or type(supervisor) ~= "string" then
        return false, "missing Band 9 bootstrap resources"
    end
    local compiler = loadstring or load
    if type(compiler) ~= "function" then return false, "Lua compiler unavailable" end
    local compiled, chunk, compile_error = pcall(compiler, stage1_source)
    if not compiled then return false, tostring(chunk) end
    if type(chunk) ~= "function" then return false, tostring(compile_error) end
    local loaded, payload = pcall(chunk)
    if not loaded then return false, tostring(payload) end
    if type(payload) ~= "table" or type(payload.words) ~= "table"
        or type(payload.size) ~= "number" then
        return false, "invalid Band 9 stage-1 table"
    end
    -- `/data/canopus` does not exist on a clean device. Ignore mkdir's status:
    -- NSH reports failure when the directory already exists, but staging is still
    -- valid in that case and the following writes are authoritative.
    run("mkdir /data/canopus")
    run("mkdir /data/canopus/inbox")
    if not write_all(STAGE2_PATH, stage2) then
        return false, "cannot stage Band 9 stage-2"
    end
    if not write_all(SUPERVISOR_PATH, supervisor) then
        return false, "cannot stage Band 9 Supervisor"
    end
    local exec_size = math.floor((payload.size + 31) / 32) * 32
    local raw_allocation, allocation_error = call_mailbox(
        profile.kmem_malloc, exec_size + 31, 0)
    if not raw_allocation or raw_allocation == 0 then
        return false, "Band 9 stage-1 Kmem allocation failed: "
            .. tostring(allocation_error or ("result=" .. tostring(raw_allocation)))
    end
    local allocation = raw_allocation + 31
        - ((raw_allocation + 31) % 32)
    if allocation < raw_allocation or allocation % 32 ~= 0 then
        release_allocation(raw_allocation)
        return false, "Band 9 stage-1 alignment failed"
    end
    if not write_words(allocation, payload.words) then
        if not release_allocation(raw_allocation) then
            return false, "stage-1 write cleanup failed; reboot before retrying"
        end
        return false, "Band 9 stage-1 write failed"
    end
    local reserved, reserve_error = reserve_stage0_region()
    if not reserved then
        if not release_allocation(raw_allocation) then
            return false, "MPU reservation cleanup failed; reboot before retrying"
        end
        return false, reserve_error
    end
    local region = call_mailbox(profile.mpu_alloc, 0, 0)
    if not region or region >= profile.mpu_region_count then
        release_stage0_region()
        if not release_allocation(raw_allocation) then
            return false, "MPU failure cleanup failed; reboot before retrying"
        end
        return false, "Band 9 MPU region unavailable"
    end
    if region == profile.stage0_region then
        release_stage0_region()
        if not release_allocation(raw_allocation) then
            return false, "MPU collision cleanup failed; reboot before retrying"
        end
        return false, "Band 9 MPU region collides with stage-0 region"
    end
    local rbar = allocation + mpu_rbar_attr(profile.exec_access_attr)
    local rlar = allocation + exec_size - 32
        + mpu_rlar_attr(profile.exec_mem_attr)
    local executed, stage_result, execution_error = barrier_and_exec(
        allocation, region, rbar, rlar)
    local cleaned = cleanup_stage1(raw_allocation, region)
    release_stage0_region()
    if not cleaned then
        return false, "stage-1 cleanup failed; reboot before retrying"
    end
    if not executed then
        return false, execution_error or "Band 9 stage-1 execution failed"
    end
    if stage_result ~= 0 then return false, stage_result_error(stage_result) end
    return true
end

local function stage_manager_icon()
    local content = read_all(MANAGER_ICON_RESOURCE, "rb")
    -- lv_img_header_t: colour format in bits 0-4 (5 = true colour with alpha),
    -- width in bits 10-20, height in bits 21-31, then RGB565 + alpha pixels.
    if type(content) ~= "string" or #content < 5
        or content:byte(1) % 32 ~= 5 then
        return false, "missing or invalid manager_icon.bin"
    end
    local header = content:byte(1) + content:byte(2) * 0x100
        + content:byte(3) * 0x10000 + content:byte(4) * 0x1000000
    local width = (header // 0x400) % 0x800
    local height = (header // 0x200000) % 0x800
    if width < 1 or height < 1 or #content ~= 4 + width * height * 3 then
        return false, "manager_icon.bin size mismatch"
    end
    local output = io.open(MANAGER_ICON_PATH, "wb")
    if not output then
        if not run("mkdir /data/canopus") then
            return false, "cannot create /data/canopus"
        end
        output = io.open(MANAGER_ICON_PATH, "wb")
    end
    if not output then return false, "cannot stage Manager icon" end
    local write_ok, write_result = pcall(output.write, output, content)
    local close_ok, close_result = pcall(output.close, output)
    if not write_ok or write_result == nil or not close_ok or close_result == nil then
        return false, "Manager icon write failed"
    end
    if read_all(MANAGER_ICON_PATH, "rb") ~= content then
        return false, "Manager icon verification failed"
    end
    return true
end

-- The Supervisor reads /data/canopus/i18n.bin when it starts.  Missing
-- pack is tolerated (the Manager falls back to English), but keeping the
-- install face and Supervisor in step needs it staged before load.
local function stage_i18n_file()
    local src = read_all(SCRIPT_PATH .. "canopus_i18n.bin", "rb")
    if type(src) ~= "string" or #src < 12 then return true end
    if read_all("/data/canopus/i18n.bin", "rb") == src then return true end
    if not write_all("/data/canopus/i18n.bin", src) then
        return false, "cannot write /data/canopus/i18n.bin"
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
    if not file then return nil, "cannot open /dev/canopus" end
    local write_ok, write_result, write_error = pcall(file.write, file, request)
    pcall(file.close, file)
    if not write_ok then return nil, "write: " .. tostring(write_error) end
    if write_result == nil then
        return nil, "write: " .. tostring(write_error or "rejected")
    end
    file = io.open(DEVICE_PATH, "rb")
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

local ERROR_HINT_KEYS = {
    [-21] = "err_21", [-22] = "err_22", [-25] = "err_25",
    [-11] = "err_11", [-6] = "err_6",
}

local function error_hint(code)
    local key = ERROR_HINT_KEYS[code]
    if key and ui ~= nil and ui.tr ~= nil then return ui.tr(key) end
    return nil
end

local function execute_step(command, arg0)
    local reply, message = exchange(command,
        command == CMD_INSTALL and string.pack("<I4", arg0 or 0) or nil, CPC2_HEADER)
    if not reply then return false, message end
    local result = u32le(reply, 28)
    if result ~= RESULT_COMPLETED then
        local err = device_error()
        local hint = error_hint(err)
        return false, string.format("result=%d error=%d%s", result, err, hint and ("\n" .. hint) or "")
    end
    return true
end

-- Manager first, then restored modules, then module pages and launcher entries.
-- Register Manager first so the native Manager UI stays accessible even if a
-- third-party module fails activation during restore. Same table as upstream's
-- maintained installer: only the first two steps are critical.
local steps = {
    { command = CMD_INSTALL, arg0 = 0,
      progress = "step_register_mgr", critical = true },
    { command = CMD_INSTALL, arg0 = 2,
      progress = "step_publish_icon", critical = true },
    { command = CMD_RESTORE_AFTER_BOOT, arg0 = 0,
      progress = "step_restore_mods", critical = false },
    { command = CMD_INSTALL, arg0 = 1,
      progress = "step_register_pages", critical = false },
    { command = CMD_INSTALL, arg0 = 2,
      progress = "step_update_apps", critical = false },
}

-- The shared UI owns the status card. A bare set_status maps to a theme
-- by colour; ui.set_status(kind, title, sub) draws the theme icon with it.
-- The card holds one short line: a long message (a supervisor-rewrite notice is
-- 60 characters) wrapped to four lines and overflowed the 176x112 card. Keep the
-- first line, capped, on the card and send the whole text to the log.
local function card_title(text)
    local line = tostring(text)
    local cut = line:find("\n")
    if cut then line = line:sub(1, cut - 1) end
    if #line > 16 then line = line:sub(1, 15) .. "\u{2026}" end
    return line
end


-- Same checkpoint vocabulary as the upstream installer's log: it is what makes
-- the supervisor verification / environment load / icon staging visible between
-- the six INSTALL steps.
local function checkpoint(text, level)
    if ui ~= nil and ui.append_log ~= nil then ui.append_log(text, level or "info") end
end

local function set_status(text, color)
    if ui ~= nil and ui.set_status ~= nil then
        local kind = "info"
        if color == '#8ff0a4' then kind = "ok" end
        if color == '#ff9a9a' then kind = "err" end
        if color == '#ffd27a' or color == '#ffd166' then kind = "warn" end
        ui.set_status(kind, card_title(text), VERSION_LABEL)
        ui.append_log(text, kind == "info" and "info" or kind)
    end
end

local function finish_run(success, message)
    run_active = false
    operation = nil
    if success then primary_mode = "open" else primary_mode = "install" end
    set_status(message, success and '#8ff0a4' or '#ff9a9a')
    if ui ~= nil then
        if ui.set_log_busy ~= nil then ui.set_log_busy(false) end
        if ui.set_install_row ~= nil then
            ui.set_install_row(success and ui.tr("open_canopus") or ui.tr("install_canopus"), true)
        end
        if ui.set_clear_enabled ~= nil then ui.set_clear_enabled(true) end
    end
    if update_rows ~= nil then update_rows() end
end

-- One INSTALL step per timer tick. The steps block on /dev/canopus, so running
-- them in a loop inside the click handler left LVGL no chance to paint: the card
-- went straight from 未安装 to the final state and the log appeared only after
-- the run. Upstream drives its installer the same way (one checkpoint per tick).
local step_index = 0
local step_timer = nil

local function stop_step_timer()
    if step_timer ~= nil then
        local old = step_timer
        step_timer = nil
        pcall(old.delete, old)
    end
end

local function run_next_step()
    step_index = step_index + 1
    local step = steps[step_index]
    if step == nil then
        stop_step_timer()
        run_phase = #steps + 1
        finish_run(true, module_warning and ui.tr("partial_error") or ui.tr("status_running"))
        if module_warning then
            checkpoint(ui.tr("warn_non_critical"), "warn")
        end
        checkpoint(ui.tr("install_done_msg"), "ok")
        return
    end
    run_phase = step_index
    local step_name = ui.tr(step.progress)
    set_status(step_name)
    checkpoint(ui.tr("step_running", step_name))
    local ok, message = execute_step(step.command, step.arg0)
    if not ok then
        if step.critical then
            stop_step_timer()
            finish_run(false, ui.tr("install_failed_title") .. ": " .. tostring(message)
                .. "\n" .. ui.tr("reboot_retry_hint"))
        else
            -- non-critical: keep going, remember the warning like upstream
            module_warning = message
            checkpoint(ui.tr("step_warn", step_name, tostring(message)), "warn")
        end
    else
        checkpoint(ui.tr("step_done", step_name), "ok")
    end
end

local function run_all_steps()
    run_active = true
    step_index = 0
    if ui ~= nil then
        if ui.set_log_busy ~= nil then ui.set_log_busy(true) end
        if ui.set_install_row ~= nil then ui.set_install_row(ui.tr("installing"), false) end
        if ui.set_clear_enabled ~= nil then ui.set_clear_enabled(false) end
    end
    if type(lvgl.Timer) ~= "function" then
        while step_index < #steps do run_next_step() end
        return true
    end
    local created_ok, timer = pcall(lvgl.Timer, {
        period = 120, repeat_count = -1, paused = true,
        cb = function() pcall(run_next_step) end,
    })
    if not created_ok or timer == nil then
        while step_index < #steps do run_next_step() end
        return true
    end
    step_timer = timer
    pcall(timer.resume, timer)
    return true
end

local resources_available = select_target() and resources_ready()
expected_fp = supervisor_fingerprint(target_id, supervisor_resource)


local function run_installer()
    local device_version = build_prop_value("ro.build.version")
    if device_version and EXPECTED_VERSION ~= "" and device_version ~= EXPECTED_VERSION then
        set_status("固件版本不匹配，已阻止 Run\n设备: " .. tostring(device_version)
            .. "\n需要: " .. EXPECTED_VERSION
            .. "\n这是另一份 AP，地址全部不适用。", '#ff9a9a')
        return
    end
    if profile.device_status == "DEVICE_REJECTED" then
        set_status(ui.tr("load_blocked") .. ": stage-0 candidate rejected\n"
            .. "Select a replacement candidate before testing.", '#ff9a9a')
        return
    end
    if run_attempted then
        set_status(ui.tr("reboot_retry_hint"), '#ff9a9a')
        return
    end
    run_attempted = true
    if ui ~= nil and ui.open_log ~= nil then
        ui.open_log(ui.tr("installing"), true)
        ui.append_log("Canopus " .. VERSION_LABEL, "dim")
        ui.append_log(ui.tr("target_fmt", tostring(target_id)), "dim")
        if ui.set_log_busy ~= nil then ui.set_log_busy(true) end
        if ui.set_install_row ~= nil then ui.set_install_row(ui.tr("installing"), false) end
    end
    checkpoint(ui.tr("recheck_sup_file"))
    local valid, validation_error = verify_module_file(supervisor_resource)
    if not valid then
        set_status("LOAD failed: " .. tostring(validation_error), '#ff9a9a')
        return
    end
    -- Upstream 1b59ee8: a resident Supervisor is detected through
    -- /data/canopus/loaded_supervisor.id before we get here (reboot_update /
    -- update_ready). Stage the manager icon first: it creates /data/canopus
    -- on a clean device, so the i18n pack and Supervisor can be written next.
    checkpoint(ui.tr("read_mgr_icon"))
    local icon_ok, icon_error = stage_manager_icon()
    if not icon_ok then
        set_status("Run failed: " .. tostring(icon_error), '#ff9a9a')
        return
    end
    checkpoint(ui.tr("mgr_icon_ready"), "ok")
    local i18n_ok, i18n_error = stage_i18n_file()
    if not i18n_ok then
        checkpoint("i18n: " .. tostring(i18n_error), "warn")
    end
    checkpoint(ui.tr("check_env_loaded"))
    if not supervisor_present() then
        checkpoint(ui.tr("load_runtime"))
        local loaded, load_error = load_supervisor()
        if not loaded or not supervisor_present() then
            set_status("LOAD failed: " .. tostring(load_error or ui.tr("no_canopus_dev"))
                .. "\n" .. ui.tr("reboot_retry_hint"), '#ff9a9a')
            return
        end
        if expected_fp then write_all(LOADED_SUPERVISOR_ID_PATH, expected_fp .. "\n") end
        checkpoint(ui.tr("sup_ready"), "ok")
    else
        checkpoint(ui.tr("dev_exists_skip"), "ok")
    end
    run_phase = 1
    set_status(ui.tr("step_running", ui.tr("step_register_mgr")))
    run_all_steps()
end

-- ===== shared installer UI ==================================================
-- Inlined verbatim from common/installer_ui.lua: the packaged face carries a
-- single main.lua, so the shared module cannot be required at runtime. Re-run
-- _work/reinline_ui.py after editing the common file, or the watchface keeps
-- the copy it was built with.
local installer_ui = (function()
-- Shared LuaLVGL installer UI for Canopus production watchfaces.
-- Matches Corona's home status card + HyperOS system action rows + a
-- KernelSU-style secondary scrollable log view.
local M = {}

local function read_text_file(path)
    if type(io) ~= "table" or type(io.open) ~= "function" then return nil end
    local ok, f = pcall(io.open, path, "rb")
    if not ok or not f then return nil end
    local data = f:read("*a")
    f:close()
    return data
end

local function normalize_lang_tag(val)
    if type(val) ~= "string" then return nil end
    local trimmed = val:match("^%s*([A-Za-z][A-Za-z_%-]*)")
    if not trimmed then return nil end
    local low = trimmed:lower()
    if low == "tw" then return "tw" end
    if low:match("^ja") then return "ja" end
    if low:match("^zh") then
        if low:match("^zh[_%-]tw") or low:match("^zh[_%-]hk") or
           low:match("^zh[_%-]mo") or low:match("^zh[_%-]hant") then
            return "tw"
        end
        return "zh"
    end
    return "en"
end

local function detect_lang()
    local cached = read_text_file("/data/canopus/lang")
    local lang = normalize_lang_tag(cached)
    if lang then return lang end

    -- Stream persist.db in small chunks so large files do not spike Lua RAM.
    if type(io) == "table" and type(io.open) == "function" then
        local ok, f = pcall(io.open, "/data/persist.db", "rb")
        if ok and f then
            local carry = ""
            local last_tag = nil
            while true do
                local chunk = f:read(4096)
                if type(chunk) ~= "string" or #chunk == 0 then break end
                local buf = carry .. chunk
                local pos = 1
                while true do
                    local s, e = buf:find("persist.locale", pos, true)
                    if not s then break end
                    local window = buf:sub(e + 1, e + 64)
                    local tag = window:match("([a-z][a-z]_[A-Z][A-Z])") or
                                window:match("([a-z][a-z]%-[A-Za-z][A-Za-z%-]*)")
                    if tag then last_tag = tag end
                    pos = e + 1
                end
                carry = (#buf > 96) and buf:sub(-96) or buf
            end
            f:close()
            lang = normalize_lang_tag(last_tag)
            if lang then return lang end
        end
    end

    for _, prop_path in ipairs({ "/etc/build.prop", "/nv/app_nv.prop", "/misc/factory.prop" }) do
        local prop = read_text_file(prop_path)
        if type(prop) == "string" then
            local val = prop:match("ro%.system%.language%s*=%s*([^\r\n]+)") or
                        prop:match("persist%.locale%s*=%s*([^\r\n]+)")
            lang = normalize_lang_tag(val)
            if lang then return lang end
        end
    end
    return "en"
end

local I18N = {
    en = {
        checking = "Checking",
        install_canopus = "Install Canopus",
        open_canopus = "Open Canopus",
        clear_env = "Clear Env",
        view_logs = "View Logs",
        tap_again_confirm = "Tap again to confirm",
        install_logs = "Install Logs",
        back = "Back",
        running_do_not_sleep = "Running, keep screen on",
        back_home = "Back to Home",

        -- Shared installer stages & messages
        check_stage1 = "Checking stage-1 loader",
        check_stage2 = "Checking stage-2 loader",
        check_supervisor = "Checking Supervisor resource",
        check_sup_format = "Checking Supervisor format & size",
        read_mgr_icon = "Reading manager icon",
        write_mgr_icon = "Writing manager icon",
        create_mgr_dir = "Creating manager directory",
        rewrite_mgr_icon = "Rewriting manager icon",
        verify_mgr_icon = "Verifying manager icon",
        prep_ext_dir = "Preparing module directory",
        mgr_icon_ready = "Manager icon ready",
        prep_boot_payload = "Preparing boot payload",
        boot_payload_written = "Boot payload written",
        read_dev_config = "Reading device install config",
        recheck_sup_file = "Rechecking Supervisor file",
        check_env_loaded = "Checking runtime environment",
        verify_env_ready = "Verifying runtime ready",
        sup_ready = "Supervisor ready (/dev/canopus)",
        dev_exists_skip = "Found /dev/canopus, skipping load",
        load_insmod = "Loading runtime (insmod)",
        load_mw_exec = "Loading runtime (mw/exec)",
        load_runtime = "Loading runtime",
        no_canopus_dev = "/dev/canopus not found",
        missing_res = "Missing resources",
        load_fw_mismatch = "Load failed, check firmware version",
        prep_boot_files = "Preparing boot files",
        boot_files_checked = "Boot files verified",
        partial_error = "Partial Error",

        step_register_mgr = "Registering Manager",
        step_publish_icon = "Publishing launcher icon",
        step_restore_mods = "Restoring enabled modules",
        step_register_pages = "Registering module pages",
        step_update_apps = "Updating app list",
        step_done = "%s done",
        step_running = "%s...",
        step_warn = "%s warning: %s",

        err_26 = "Failed to publish module entry; check Manager",
        err_21 = "Out of memory: module image too large",
        err_22 = "Module failed to start, rolled back",
        err_25 = "Module crash-looped and was disabled",
        err_11 = "Registry corrupted, protected automatically",
        err_6 = "Module load failed; check firmware compatibility",

        start_failed = "Start Failed",
        timer_unavail = "Timer unavailable",
        log_timer_err = "Cannot start progress timer: %s",
        exec_failed = "Exec Failed",
        check_logs = "Check logs",
        open_failed = "Open Failed",
        log_open_err = "Cannot open Canopus Manager: %s",
        install_blocked = "Install Blocked",
        log_cand_rejected = "Stage-0 candidate address rejected.",
        load_blocked = "Blocked",
        cand_rejected = "Candidate rejected",
        installing = "Installing",
        target_fmt = "Target: %s",
        install_done_msg = "Installed. Open 'Canopus Manager' from app list.",
        install_done_warn_msg = "Manager ready with module warnings; check 'Canopus Manager'.",
        clearing = "Clearing",
        op_clear_data = "Action: remove /data/canopus",
        removing_data = "Removing /data/canopus",
        clear_cmd_failed = "Clear command failed",
        data_removed = "/data/canopus removed",
        cleared_reboot_msg = "Cleared. Reboot band before reinstalling.",
        cleared_ready_msg = "Cleared. Ready to reinstall.",

        fw_unsupported = "Unsupported FW",
        unknown_ver = "Unknown",
        ver_mismatch = "Version mismatch",
        status_running = "Running",
        status_not_installed = "Not Installed",
        pkg_error = "Package Error",
        res_incomplete = "Missing resources",
        install_done_title = "Installed",
        install_warn_title = "Installed (Warnings)",
        warn_non_critical = "Non-critical warnings occurred; check Manager.",
        status_mod_warn = "Check Manager",
        log_back_hint = "Tap below to return home",
        install_failed_title = "Install Failed",
        failed_step_fmt = "Failed step: %s",
        init_step = "Init",
        reboot_retry_hint = "Please reboot band and retry",
        reboot_retry_sub = "Reboot & retry",
        clear_done_title = "Cleared",
        need_reboot = "Reboot Needed",
        env_cleared = "Env cleared",
        clear_failed_title = "Clear Failed",

        status_reboot_update = "Update",
        sub_reboot_update = "Reboot to apply",
        status_update_ready = "Update",
        reboot_to_update = "Reboot to Update",
        reboot_device = "Reboot Device",
        tap_again_reboot = "Confirm Reboot",
        complete_update = "Finish Update",
        preparing_update = "Updating",
        rebooting_title = "Rebooting",
        update_old_running = "Older Canopus is running in RAM; a reboot is required before activating the new version.",
        update_boot_synced = "Pinned boot files updated; the new version will start after reboot.",
        update_rebooting = "Rebooting device... After reboot, return here and tap 'Finish Update'.",
        reboot_only_msg = "Rebooting device...",
        update_reboot_manual = "Auto-reboot unavailable. Reboot via Settings -> System -> Reboot, then return here.",
    },
    zh = {
        checking = "检查中",
        install_canopus = "安装 Canopus",
        open_canopus = "打开 Canopus",
        clear_env = "清理环境",
        view_logs = "查看日志",
        tap_again_confirm = "再次点击确认",
        install_logs = "安装日志",
        back = "返回",
        running_do_not_sleep = "执行中，请勿熄屏",
        back_home = "返回首页",

        check_stage1 = "检查第一阶段加载资源",
        check_stage2 = "检查第二阶段加载资源",
        check_supervisor = "检查 Supervisor 资源",
        check_sup_format = "检查 Supervisor 格式与大小",
        read_mgr_icon = "读取并校验管理器图标",
        write_mgr_icon = "写入管理器图标",
        create_mgr_dir = "创建管理器资源目录",
        rewrite_mgr_icon = "重新写入管理器图标",
        verify_mgr_icon = "回读校验管理器图标",
        prep_ext_dir = "准备外部模块安装目录",
        mgr_icon_ready = "管理器图标已就绪",
        prep_boot_payload = "准备固化启动载荷",
        boot_payload_written = "固化启动载荷已写入",
        read_dev_config = "读取设备安装配置",
        recheck_sup_file = "复核 Supervisor 文件",
        check_env_loaded = "检查运行环境是否已加载",
        verify_env_ready = "确认运行环境已就绪",
        sup_ready = "Supervisor 已就绪 (/dev/canopus)",
        dev_exists_skip = "检测到 /dev/canopus 已存在，跳过加载",
        load_insmod = "正在载入运行环境 (insmod)",
        load_mw_exec = "正在载入运行环境 (mw/exec)",
        load_runtime = "正在载入运行环境",
        no_canopus_dev = "未检测到 /dev/canopus",
        missing_res = "缺少安装资源",
        load_fw_mismatch = "载入失败，请确认固件版本匹配",
        prep_boot_files = "准备固化启动文件",
        boot_files_checked = "固化启动文件已检查",
        partial_error = "部分异常",

        step_register_mgr = "注册管理器",
        step_publish_icon = "发布桌面图标",
        step_restore_mods = "加载已启用模块",
        step_register_pages = "注册模块页面",
        step_update_apps = "更新应用列表",
        step_done = "%s完成",
        step_running = "正在%s",
        step_warn = "%s警告: %s",

        err_26 = "模块桌面入口发布失败，可在管理器中查看",
        err_21 = "内存不足：模块镜像过大，请缩小模块体积",
        err_22 = "模块启动失败，已自动回退到上一版本",
        err_25 = "模块连续崩溃，已被安全隔离并停用",
        err_11 = "注册表数据异常，已自动保护",
        err_6 = "模块加载失败，请检查模块与设备固件是否兼容",

        start_failed = "启动失败",
        timer_unavail = "定时器不可用",
        log_timer_err = "无法启动进度显示: %s",
        exec_failed = "执行失败",
        check_logs = "查看日志排查",
        open_failed = "打开失败",
        log_open_err = "无法打开 Canopus 管理器: %s",
        install_blocked = "已阻止安装",
        log_cand_rejected = "当前 stage-0 候选地址已被拒绝，禁止加载。",
        load_blocked = "禁止加载",
        cand_rejected = "候选地址已拒",
        installing = "正在安装",
        target_fmt = "目标: %s",
        install_done_msg = "安装完成，请从应用列表打开「Canopus 管理器」",
        install_done_warn_msg = "管理器已就绪，部分模块加载异常，请打开「Canopus 管理器」查看",
        clearing = "正在清理",
        op_clear_data = "操作: 清理 /data/canopus",
        removing_data = "正在删除 /data/canopus",
        clear_cmd_failed = "清理命令执行失败",
        data_removed = "/data/canopus 已移除",
        cleared_reboot_msg = "环境已清理，请重启手环后再重新安装",
        cleared_ready_msg = "环境已清理，可直接重新安装",

        fw_unsupported = "固件不支持",
        unknown_ver = "未知版本",
        ver_mismatch = "版本不匹配",
        status_running = "运行中",
        status_not_installed = "未安装",
        pkg_error = "安装包异常",
        res_incomplete = "资源不完整",
        install_done_title = "安装完成",
        install_warn_title = "安装完成（有警告）",
        warn_non_critical = "部分非关键步骤存在警告，可进入管理器排查。",
        status_mod_warn = "请进管理器排查",
        log_back_hint = "可点击下方按钮返回首页",
        install_failed_title = "安装失败",
        failed_step_fmt = "失败步骤: %s",
        init_step = "初始化",
        reboot_retry_hint = "请重启手环后再试",
        reboot_retry_sub = "请重启后重试",
        clear_done_title = "清理完成",
        need_reboot = "需重启",
        env_cleared = "环境已清理",
        clear_failed_title = "清理失败",

        status_reboot_update = "重启更新",
        sub_reboot_update = "重启后激活新版",
        status_update_ready = "待更新",
        reboot_to_update = "重启并更新",
        reboot_device = "重启设备",
        tap_again_reboot = "再次点击重启",
        complete_update = "完成更新",
        preparing_update = "准备更新",
        rebooting_title = "正在重启",
        update_old_running = "检测到旧版 Canopus 正在内存中运行，无法热替换，需重启后再激活新版。",
        update_boot_synced = "已同步更新固化启动文件，重启后将自动生效。",
        update_rebooting = "正在重启设备... 重启完成后请回到本表盘点击「完成更新」。",
        reboot_only_msg = "正在重启设备...",
        update_reboot_manual = "未能自动重启，请手动前往「设置 → 系统操作 → 重启」，重启后回到本表盘完成更新。",
    },
    tw = {
        checking = "檢查中",
        install_canopus = "安裝 Canopus",
        open_canopus = "開啟 Canopus",
        clear_env = "清理環境",
        view_logs = "查看日誌",
        tap_again_confirm = "再次點擊確認",
        install_logs = "安裝日誌",
        back = "返回",
        running_do_not_sleep = "執行中，請勿熄屏",
        back_home = "返回首頁",

        check_stage1 = "檢查第一階段載入資源",
        check_stage2 = "檢查第二階段載入資源",
        check_supervisor = "檢查 Supervisor 資源",
        check_sup_format = "檢查 Supervisor 格式與大小",
        read_mgr_icon = "讀取並校驗管理器圖示",
        write_mgr_icon = "寫入管理器圖示",
        create_mgr_dir = "建立管理器資源目錄",
        rewrite_mgr_icon = "重新寫入管理器圖示",
        verify_mgr_icon = "回讀校驗管理器圖示",
        prep_ext_dir = "準備外部模組安裝目錄",
        mgr_icon_ready = "管理器圖示已就緒",
        prep_boot_payload = "準備固化啟動載荷",
        boot_payload_written = "固化啟動載荷已寫入",
        read_dev_config = "讀取裝置安裝配置",
        recheck_sup_file = "複核 Supervisor 檔案",
        check_env_loaded = "檢查運行環境是否已載入",
        verify_env_ready = "確認運行環境已就緒",
        sup_ready = "Supervisor 已就緒 (/dev/canopus)",
        dev_exists_skip = "偵測到 /dev/canopus 已存在，跳過載入",
        load_insmod = "正在載入運行環境 (insmod)",
        load_mw_exec = "正在載入運行環境 (mw/exec)",
        load_runtime = "正在載入運行環境",
        no_canopus_dev = "未偵測到 /dev/canopus",
        missing_res = "缺少安裝資源",
        load_fw_mismatch = "載入失敗，請確認韌體版本相符",
        prep_boot_files = "準備固化啟動檔案",
        boot_files_checked = "固化啟動檔案已檢查",
        partial_error = "部分異常",

        step_register_mgr = "註冊管理器",
        step_publish_icon = "發布桌面圖示",
        step_restore_mods = "載入已啟用模組",
        step_register_pages = "註冊模組頁面",
        step_update_apps = "更新應用列表",
        step_done = "%s完成",
        step_running = "正在%s",
        step_warn = "%s警告: %s",

        err_26 = "模組桌面入口發布失敗，可在管理器中查看",
        err_21 = "記憶體不足：模組映像過大，請縮小模組體積",
        err_22 = "模組啟動失敗，已自動還原到上一版本",
        err_25 = "模組連續崩潰，已被安全隔離並停用",
        err_11 = "註冊表資料異常，已自動保護",
        err_6 = "模組載入失敗，請檢查模組與裝置韌體是否相容",

        start_failed = "啟動失敗",
        timer_unavail = "計時器不可用",
        log_timer_err = "無法啟動進度顯示: %s",
        exec_failed = "執行失敗",
        check_logs = "查看日誌排查",
        open_failed = "開啟失敗",
        log_open_err = "無法開啟 Canopus 管理器: %s",
        install_blocked = "已阻止安裝",
        log_cand_rejected = "目前 stage-0 候選位址已被拒絕，禁止載入。",
        load_blocked = "禁止載入",
        cand_rejected = "候選位址已拒",
        installing = "正在安裝",
        target_fmt = "目標: %s",
        install_done_msg = "安裝完成，請從應用列表開啟「Canopus 管理器」",
        install_done_warn_msg = "管理器已就緒，部分模組載入異常，請開啟「Canopus 管理器」查看",
        clearing = "正在清理",
        op_clear_data = "操作: 清理 /data/canopus",
        removing_data = "正在刪除 /data/canopus",
        clear_cmd_failed = "清理指令執行失敗",
        data_removed = "/data/canopus 已移除",
        cleared_reboot_msg = "環境已清理，請重啟手環後再重新安裝",
        cleared_ready_msg = "環境已清理，可直接重新安裝",

        fw_unsupported = "韌體不支援",
        unknown_ver = "未知版本",
        ver_mismatch = "版本不相符",
        status_running = "運行中",
        status_not_installed = "未安裝",
        pkg_error = "安裝包異常",
        res_incomplete = "資源不完整",
        install_done_title = "安裝完成",
        install_warn_title = "安裝完成（有警告）",
        warn_non_critical = "部分非關鍵步驟存在警告，可進入管理器排查。",
        status_mod_warn = "請進管理器排查",
        log_back_hint = "可點擊下方按鈕返回首頁",
        install_failed_title = "安裝失敗",
        failed_step_fmt = "失敗步驟: %s",
        init_step = "初始化",
        reboot_retry_hint = "請重啟手環後再試",
        reboot_retry_sub = "請重啟後重試",
        clear_done_title = "清理完成",
        need_reboot = "需重啟",
        env_cleared = "環境已清理",
        clear_failed_title = "清理失敗",

        status_reboot_update = "重啟更新",
        sub_reboot_update = "重啟後啟用新版",
        status_update_ready = "待更新",
        reboot_to_update = "重啟並更新",
        reboot_device = "重啟裝置",
        tap_again_reboot = "再次點擊重啟",
        complete_update = "完成更新",
        preparing_update = "準備更新",
        rebooting_title = "正在重啟",
        update_old_running = "偵測到舊版 Canopus 正在記憶體中運行，無法熱替換，需重啟後再啟用新版。",
        update_boot_synced = "已同步更新固化啟動檔案，重啟後將自動生效。",
        update_rebooting = "正在重啟裝置... 重啟完成後請回到本錶盤點擊「完成更新」。",
        reboot_only_msg = "正在重啟裝置...",
        update_reboot_manual = "未能自動重啟，請手動前往「設定 → 系統操作 → 重啟」，重啟後回到本錶盤完成更新。",
    },
    ja = {
        checking = "確認中",
        install_canopus = "Canopus を導入",
        open_canopus = "Canopus を開く",
        clear_env = "環境を消去",
        view_logs = "ログを見る",
        tap_again_confirm = "もう一度タップで確認",
        install_logs = "導入ログ",
        back = "戻る",
        running_do_not_sleep = "実行中、画面を点灯したままに",
        back_home = "ホームへ戻る",

        check_stage1 = "Stage-1 ローダーを確認中",
        check_stage2 = "Stage-2 ローダーを確認中",
        check_supervisor = "Supervisor リソースを確認中",
        check_sup_format = "Supervisor 形式とサイズを確認中",
        read_mgr_icon = "マネージャーアイコンを読込中",
        write_mgr_icon = "マネージャーアイコンを書込中",
        create_mgr_dir = "マネージャーディレクトリを作成中",
        rewrite_mgr_icon = "マネージャーアイコンを再書込中",
        verify_mgr_icon = "マネージャーアイコンを検証中",
        prep_ext_dir = "モジュールディレクトリを準備中",
        mgr_icon_ready = "アイコンの準備完了",
        prep_boot_payload = "起動ペイロードを準備中",
        boot_payload_written = "起動ペイロードを書込済み",
        read_dev_config = "デバイス設定を読込中",
        recheck_sup_file = "Supervisor ファイルを再確認中",
        check_env_loaded = "実行環境の状態を確認中",
        verify_env_ready = "実行環境の準備完了を確認中",
        sup_ready = "Supervisor 準備完了 (/dev/canopus)",
        dev_exists_skip = "/dev/canopus 検出済み、読込をスキップ",
        load_insmod = "実行環境を読込中 (insmod)",
        load_mw_exec = "実行環境を読込中 (mw/exec)",
        load_runtime = "実行環境を読込中",
        no_canopus_dev = "/dev/canopus が見つかりません",
        missing_res = "リソース不足",
        load_fw_mismatch = "読込失敗、FW バージョンを確認してください",
        prep_boot_files = "起動ファイルを準備中",
        boot_files_checked = "起動ファイルを確認済み",
        partial_error = "一部エラー",

        step_register_mgr = "マネージャー登録",
        step_publish_icon = "ランチャーアイコン公開",
        step_restore_mods = "有効モジュール復元",
        step_register_pages = "モジュールページ登録",
        step_update_apps = "アプリ一覧更新",
        step_done = "%s 完了",
        step_running = "%s 中...",
        step_warn = "%s 警告: %s",

        err_26 = "モジュール入口の公開に失敗、マネージャーで確認してください",
        err_21 = "メモリ不足：モジュールイメージが大きすぎます",
        err_22 = "起動失敗のため前のバージョンへ戻しました",
        err_25 = "連続クラッシュのためモジュールを無効化しました",
        err_11 = "レジストリ異常を検出し自動保護しました",
        err_6 = "読込失敗、FW との互換性を確認してください",

        start_failed = "開始失敗",
        timer_unavail = "タイマー利用不可",
        log_timer_err = "進捗タイマー開始失敗: %s",
        exec_failed = "実行失敗",
        check_logs = "ログを確認してください",
        open_failed = "起動失敗",
        log_open_err = "Canopus マネージャーを開けません: %s",
        install_blocked = "導入をブロック",
        log_cand_rejected = "stage-0 候補アドレスが拒否されました。",
        load_blocked = "ブロック済み",
        cand_rejected = "候補アドレス拒否",
        installing = "導入中",
        target_fmt = "対象: %s",
        install_done_msg = "導入完了。アプリ一覧から「Canopus マネージャー」を開いてください。",
        install_done_warn_msg = "準備完了（一部警告あり）。「Canopus マネージャー」で確認してください。",
        clearing = "消去中",
        op_clear_data = "操作: /data/canopus を削除",
        removing_data = "/data/canopus を削除中",
        clear_cmd_failed = "消去コマンド失敗",
        data_removed = "/data/canopus を削除しました",
        cleared_reboot_msg = "消去完了。再起動後に再導入してください。",
        cleared_ready_msg = "消去完了。再導入できます。",

        fw_unsupported = "FW 非対応",
        unknown_ver = "不明",
        ver_mismatch = "バージョン不一致",
        status_running = "稼働中",
        status_not_installed = "未導入",
        pkg_error = "パッケージ異常",
        res_incomplete = "リソース不足",
        install_done_title = "導入完了",
        install_warn_title = "導入完了（警告あり）",
        warn_non_critical = "非重要な警告が発生しました。マネージャーで確認してください。",
        status_mod_warn = "マネージャーで確認",
        log_back_hint = "下のボタンでホームへ戻ります",
        install_failed_title = "導入失敗",
        failed_step_fmt = "失敗ステップ: %s",
        init_step = "初期化",
        reboot_retry_hint = "バンドを再起動して再試行してください",
        reboot_retry_sub = "再起動して再試行",
        clear_done_title = "消去完了",
        need_reboot = "要再起動",
        env_cleared = "環境を消去済み",
        clear_failed_title = "消去失敗",

        status_reboot_update = "要再起動",
        sub_reboot_update = "再起動後に更新",
        status_update_ready = "更新待機",
        reboot_to_update = "再起動して更新",
        reboot_device = "再起動する",
        tap_again_reboot = "もう一度で再起動",
        complete_update = "更新を完了",
        preparing_update = "更新を準備中",
        rebooting_title = "再起動中",
        update_old_running = "旧版 Canopus がメモリ上で稼働中のため、新版を有効にするには再起動が必要です。",
        update_boot_synced = "起動ファイルを更新しました。再起動後に新版が自動で有効になります。",
        update_rebooting = "再起動中... 起動後にこの文字盤を開き「更新を完了」をタップしてください。",
        reboot_only_msg = "デバイスを再起動中...",
        update_reboot_manual = "自動再起動できませんでした。設定 → システム → 再起動 の後にこの文字盤を開いてください。",
    },
}

M.lang = detect_lang()
for k in pairs(I18N) do
    if k ~= M.lang then
        I18N[k] = nil
    end
end
collectgarbage("collect")

function M.tr(key, ...)
    local dict = I18N[M.lang]
    local tpl = (dict and dict[key]) or tostring(key)
    if select("#", ...) > 0 then
        local ok, formatted = pcall(string.format, tpl, ...)
        if ok then return formatted end
    end
    return tpl
end

-- Inactive language tables are discarded at load time to save RAM, so
-- runtime language changes take effect on the next installer launch.
function M.refresh_lang()
    return M.lang
end

function M.stage_i18n_pack(script_path)
    if type(io) ~= "table" or type(io.open) ~= "function" then return true end
    local src = read_text_file((script_path or "") .. "canopus_i18n.bin")
    if type(src) ~= "string" or #src < 12 then
        return false, "missing canopus_i18n.bin"
    end
    local dst_path = "/data/canopus/i18n.bin"
    if read_text_file(dst_path) == src then
        return true
    end
    local out = io.open(dst_path, "wb")
    if not out then
        return false, "cannot stage i18n.bin"
    end
    local ok_w, res_w = pcall(out.write, out, src)
    local ok_c, res_c = pcall(out.close, out)
    if not ok_w or res_w == nil or not ok_c or res_c == nil then
        return false, "i18n.bin write failed"
    end
    return true
end

local LOADED_SUPERVISOR_ID_PATH = "/data/canopus/loaded_supervisor.id"
local STAGED_SUPERVISOR_ID_PATH = "/data/canopus/staged_supervisor.id"

local function trim_text(value)
    if type(value) ~= "string" then return nil end
    local trimmed = value:match("^%s*(.-)%s*$")
    if not trimmed or trimmed == "" then return nil end
    return trimmed
end

local function write_text_file(path, text)
    if type(io) ~= "table" or type(io.open) ~= "function" then return false end
    local ok, out = pcall(io.open, path, "wb")
    if not ok or not out then return false end
    local ok_w, res_w = pcall(out.write, out, tostring(text or ""))
    local ok_c, res_c = pcall(out.close, out)
    return ok_w and res_w ~= nil and ok_c and res_c ~= nil
end

function M.file_exists(path)
    if type(io) ~= "table" or type(io.open) ~= "function" then return false end
    local ok, f = pcall(io.open, path, "rb")
    if ok and f then
        f:close()
        return true
    end
    return false
end

-- Streaming Adler-32 + size fingerprint so large Supervisor ELFs never spike
-- Lua RAM and remain compatible across Lua 5.1/5.3/5.4 without bitwise ops.
function M.supervisor_fingerprint(target_id, path)
    if type(target_id) ~= "string" or type(path) ~= "string" then return nil end
    if type(io) ~= "table" or type(io.open) ~= "function" then return nil end
    local ok, f = pcall(io.open, path, "rb")
    if not ok or not f then return nil end
    local byte = string.byte
    local s1, s2, size = 1, 0, 0
    while true do
        local chunk = f:read(1024)
        if type(chunk) ~= "string" or #chunk == 0 then break end
        local n = #chunk
        size = size + n
        for i = 1, n do
            s1 = s1 + byte(chunk, i)
            s2 = s2 + s1
        end
        s1 = s1 % 65521
        s2 = s2 % 65521
    end
    f:close()
    if size <= 0 then return nil end
    return string.format("%s:%d:%04x%04x", target_id, size, s2, s1)
end

function M.read_loaded_id()
    return trim_text(read_text_file(LOADED_SUPERVISOR_ID_PATH))
end

function M.write_loaded_id(fp)
    if type(fp) ~= "string" or fp == "" then return false end
    return write_text_file(LOADED_SUPERVISOR_ID_PATH, fp .. "\n")
end

function M.write_staged_id(fp)
    if type(fp) ~= "string" or fp == "" then return false end
    return write_text_file(STAGED_SUPERVISOR_ID_PATH, fp .. "\n")
end

function M.has_pinned_boot_files()
    return M.file_exists("/data/canopus/boot.lua")
        or M.file_exists("/data/canopus/b")
        or M.file_exists("/data/canopus/supervisor.elf")
end

-- Returns one of:
--   "running"       : /dev/canopus is active and matches this watchface
--   "update_reboot" : /dev/canopus is active, but an older/different version is in RAM
--   "update_ready"  : /dev/canopus is absent after reboot, prior Canopus data exists
--   "not_installed" : fresh install
function M.check_runtime_state(present, expected_fp)
    local loaded = M.read_loaded_id()
    if present then
        if not expected_fp or loaded == expected_fp then
            return "running"
        end
        return "update_reboot"
    end
    if expected_fp and loaded and loaded ~= expected_fp then
        return "update_ready"
    end
    if not loaded and (M.file_exists("/data/canopus/registry.bin")
        or M.file_exists("/data/canopus/manager_icon.bin")) then
        return "update_ready"
    end
    return "not_installed"
end

local STATUS_THEMES = {
    idle = { bg = 0x676767, sub = 0xe2e2e2, asset = "status_idle.bin" },
    ok = { bg = 0x1da362, sub = 0xc6e8d8, asset = "status_ok.bin" },
    warn = { bg = 0xdf9725, sub = 0xf7e5c8, asset = "status_warn.bin" },
    err = { bg = 0xda593c, sub = 0xf6d5ce, asset = "status_err.bin" },
}

local LOG_STYLES = {
    info = { color = 0x7ec4ff, prefix = "> " },
    ok = { color = 0x5ce08d, prefix = "+ " },
    warn = { color = 0xffbd44, prefix = "! " },
    err = { color = 0xff6b6b, prefix = "x " },
    dim = { color = 0x9aa4b2, prefix = "- " },
    raw = { color = 0xd8dee9, prefix = "" },
}

local CLEAR_CONFIRM_MS = 4000

function M.create(lvgl, opts)
    opts = opts or {}
    local script_path = opts.script_path or SCRIPT_PATH or ""
    local width = lvgl.HOR_RES()
    local height = lvgl.VER_RES()
    local xwide = width >= 400
    local wide = width >= 300

    -- Band 9 / 9 NFC (192x490). Narrower than the shared narrow tier, whose
    -- 204-wide card and 92x97 icon do not fit. The status art is generated at
    -- exactly icon_w x icon_h (the firmware cannot scale v8 ARGB8888), so this
    -- table and the `band9` asset variant must stay in step.
    local layout = width < 204 and {
        header_h = 56, header_x = 0, header_y = 4, header_font = 24,
        card_w = 176, card_h = 104, card_gap_top = 8, card_gap_bottom = 10,
        row_w = 176, row_h = 56, row_gap = 10, row_radius = 20, row_font = 22,
        icon_w = 56, icon_h = 60, icon_x = 112, icon_y = 22,
        text_col_w = 98, text_x = 10, title_font = 24, title_y = 12, sub_font = 15, sub_y = 58,
        scroll_y = 64, scroll_h = 384, scroll_pad_x = 8, scroll_radius = 18, log_font = 12,
        back_w = 160, back_h = 46, back_y = 440, back_font = 18,
    } or (xwide and {
        header_h = 72, header_x = 45, header_mid = true, header_font = 32, clock_medium = false,
        card_w = 416, card_h = 120, card_gap_top = 0, card_gap_bottom = 8,
        row_w = 416, row_h = 84, row_gap = 8, row_radius = 32, row_font = 34,
        icon_w = 138, icon_h = 145, icon_x = 278, icon_y = -12,
        text_col_w = 258, text_x = 20, title_font = 36, title_y = 18, sub_font = 28, sub_y = 64,
        scroll_y = 72, scroll_h = 340, scroll_pad_x = 20, scroll_radius = 32, log_font = 22,
        back_w = 368, back_h = 72, back_y = 422, back_font = 30,
    } or (wide and {
        header_h = 56, header_x = 18, header_y = 10, header_font = 32,
        card_w = 324, card_h = 100, card_gap_top = 12, card_gap_bottom = 12,
        row_w = 324, row_h = 72, row_gap = 12, row_radius = 24, row_font = 28,
        icon_w = 138, icon_h = 145, icon_x = 186, icon_y = -7,
        text_col_w = 183, text_x = 14, title_font = 32, title_y = 12, sub_font = 22, sub_y = 54,
        scroll_y = 64, scroll_h = 336, scroll_pad_x = 12, scroll_radius = 20, log_font = 18,
        back_w = 324, back_h = 60, back_y = 408, back_font = 24,
    } or {
        header_h = 68, header_x = 0, header_y = 3, header_font = 24,
        card_w = 204, card_h = 100, card_gap_top = 18, card_gap_bottom = 14,
        row_w = 204, row_h = 74, row_gap = 12, row_radius = 24, row_font = 24,
        icon_w = 92, icon_h = 97, icon_x = 133, icon_y = 1,
        text_col_w = 134, text_x = 14, title_font = 30, title_y = 14, sub_font = 17, sub_y = 54,
        scroll_y = 74, scroll_h = 348, scroll_pad_x = 10, scroll_radius = 20, log_font = 14,
        back_w = 172, back_h = 58, back_y = 432, back_font = 20,
    }))

    local card_w = layout.card_w
    local card_h = layout.card_h
    local row_w = layout.row_w
    local row_h = layout.row_h
    local row_gap = layout.row_gap
    local card_x = math.floor((width - card_w) / 2)
    local row_x = math.floor((width - row_w) / 2)
    local header_h = layout.header_h
    local card_y = header_h + layout.card_gap_top
    local install_y = card_y + card_h + layout.card_gap_bottom
    local clear_y = install_y + row_h + row_gap
    local log_y = clear_y + row_h + row_gap

    local FLAG = lvgl.FLAG or {}
    local ALIGN = lvgl.ALIGN or {}
    local EVENT = lvgl.EVENT or {}

    local function make_font(size, medium)
        local name = medium and "MiSans-Medium" or "MiSans-Regular"
        local ok, f = pcall(lvgl.Font, name, size)
        if ok and f then return f end
        return lvgl.Font("MiSans-Regular", size)
    end

    local function pos(x, y)
        return { type = ALIGN.TOP_LEFT or 1, x_ofs = x, y_ofs = y }
    end

    -- Watchface containers must clear SCROLLABLE and add CLICKABLE + EVENT_BUBBLE
    -- so long-press gestures bubble up to the firmware watchface selector.
    local function enable_watchface_bubble(obj, clickable)
        if FLAG.SCROLLABLE then obj:clear_flag(FLAG.SCROLLABLE) end
        if clickable and FLAG.CLICKABLE then obj:add_flag(FLAG.CLICKABLE) end
        if FLAG.EVENT_BUBBLE then obj:add_flag(FLAG.EVENT_BUBBLE) end
    end

    local function bind_click(obj, fn)
        if EVENT.CLICKED and obj.onevent then
            obj:onevent(EVENT.CLICKED, function() fn() end)
        elseif obj.onClicked then
            obj:onClicked(function() fn() end)
        end
    end

    local clock_widgets = {}
    local clock_arc_digits = {}
    local clock_hour, clock_min = nil, nil
    if type(os) == "table" and type(os.date) == "function" then
        local ok_d, now = pcall(os.date, "*t")
        if ok_d and type(now) == "table" then
            clock_hour = tonumber(now.hour)
            clock_min = tonumber(now.min)
        end
    end

    local function format_clock()
        if clock_hour and clock_min then
            return string.format("%02d:%02d", clock_hour % 24, clock_min % 60)
        end
        return ""
    end

    local function refresh_clocks()
        local text = format_clock()
        for i = 1, #clock_widgets do
            clock_widgets[i]:set { text = text }
        end
        for i = 1, #clock_arc_digits do
            clock_arc_digits[i]:set { text = text:sub(i, i) }
        end
    end

    -- Build a HyperOS-aligned page header:
    -- XWide (REDMI Watch 6): 432x72 lvx_page_title with left title (x=45, Medium 32)
    -- and right timeview (x=-45, Regular 32), vertically centered.
    -- Wide (Band 10 Pro): left title (x=18, y=10, 32px) + right time (x=-18, y=10, 32px).
    -- Narrow (Band 11): top curved time along the pill arc + centered title (y=36, 26px).
    local function create_header(parent, title_text, bubble)
        local title_label, clock_obj
        if wide then
            if layout.header_mid then
                local header_box = lvgl.Object(parent, {
                    w = width, h = layout.header_h,
                    bg_color = 0x000000, bg_opa = lvgl.OPA(100),
                    border_width = 0, pad_all = 0, radius = 0,
                    align = pos(0, 0),
                })
                if bubble then
                    enable_watchface_bubble(header_box, true)
                elseif FLAG.SCROLLABLE then
                    header_box:clear_flag(FLAG.SCROLLABLE)
                end
                title_label = lvgl.Label(header_box, {
                    text_font = make_font(layout.header_font, true),
                    text = title_text,
                    text_color = 0xffffff,
                    align = { type = ALIGN.LEFT_MID or 7, x_ofs = layout.header_x, y_ofs = 0 },
                })
                clock_obj = lvgl.Label(header_box, {
                    text_font = make_font(layout.header_font, layout.clock_medium ~= false),
                    text = format_clock(),
                    text_color = 0xffffff,
                    align = { type = ALIGN.RIGHT_MID or 8, x_ofs = -layout.header_x, y_ofs = 0 },
                })
            else
                title_label = lvgl.Label(parent, {
                    text_font = make_font(layout.header_font, true),
                    text = title_text,
                    text_color = 0xffffff,
                    align = pos(layout.header_x, layout.header_y),
                })
                clock_obj = lvgl.Label(parent, {
                    text_font = make_font(layout.header_font, true),
                    text = format_clock(),
                    text_color = 0xffffff,
                    align = { type = ALIGN.TOP_RIGHT or 3, x_ofs = -layout.header_x, y_ofs = layout.header_y },
                })
            end
            clock_widgets[#clock_widgets + 1] = clock_obj
        else
            local text_align_center = (lvgl.TEXT_ALIGN and lvgl.TEXT_ALIGN.CENTER) or 2
            if width < 204 then
                -- Band 9: CurvedLabel 在这个固件上画不出正常字（设 text_font 花、
                -- 不设全空）。改用 5 个普通 Label 沿弧线摆 HH:MM（中间高、两边低）。
                local text0 = format_clock()
                for i = 1, 5 do
                    local d = i - 3
                    local lbl = lvgl.Label(parent, {
                        text_font = make_font(24, true),
                        text = text0:sub(i, i),
                        text_color = 0xffffff,
                        align = { type = ALIGN.TOP_MID or 2,
                                  x_ofs = d * 15,
                                  y_ofs = 3 + math.floor((d * d + 1) / 2) },
                    })
                    clock_arc_digits[#clock_arc_digits + 1] = lbl
                end
                clock_obj = clock_arc_digits[#clock_arc_digits - 2]
            elseif type(lvgl.CurvedLabel) == "function" then
                -- 按 MiWatchLuaWatchfaces 的 CurvedLabelTest 样例：只给
                -- align/bg_color/text_color/angle_start/angle_range/radius/text，
                -- 不设 text_font（设了会把字形画花）——用控件默认字体。
                clock_obj = lvgl.CurvedLabel(parent, {
                    radius = 84,
                    angle_start = 180,
                    angle_range = 180,
                    text_color = 0xffffff,
                    text = format_clock(),
                    align = { type = ALIGN.TOP_MID or 2, x_ofs = 0, y_ofs = 3 },
                })
            else
                clock_obj = lvgl.Label(parent, {
                    text_font = make_font(24, true),
                    text = format_clock(),
                    text_color = 0xffffff,
                    align = { type = ALIGN.TOP_MID or 2, x_ofs = 0, y_ofs = 3 },
                })
            end
            if width >= 204 then clock_widgets[#clock_widgets + 1] = clock_obj end
            clock_widgets[#clock_widgets + 1] = clock_obj
            title_label = lvgl.Label(parent, {
                text_font = make_font(26, true),
                text = title_text,
                text_color = 0xffffff,
                align = { type = ALIGN.TOP_MID or 2, x_ofs = 0, y_ofs = 36 },
            })
        end
        if bubble then
            enable_watchface_bubble(title_label, false)
            enable_watchface_bubble(clock_obj, false)
        else
            if FLAG.SCROLLABLE then title_label:clear_flag(FLAG.SCROLLABLE) end
            if FLAG.SCROLLABLE then clock_obj:clear_flag(FLAG.SCROLLABLE) end
        end
        if FLAG.CLICKABLE then clock_obj:clear_flag(FLAG.CLICKABLE) end
        return title_label
    end

    local rootbase = lvgl.Object(nil, {
        w = width, h = height,
        bg_color = 0x000000, bg_opa = lvgl.OPA(100),
        border_width = 0, pad_all = 0, radius = 0,
    })
    enable_watchface_bubble(rootbase, true)

    local home_page = lvgl.Object(rootbase, {
        w = width, h = height,
        bg_color = 0x000000, bg_opa = lvgl.OPA(100),
        border_width = 0, pad_all = 0, radius = 0,
        align = pos(0, 0),
    })
    enable_watchface_bubble(home_page, true)

    create_header(home_page, opts.title or "Canopus", true)

    -- Pure status display card matching Corona's home card (radius 32, clip_corner).
    local status_card = lvgl.Object(home_page, {
        w = card_w, h = card_h,
        bg_color = STATUS_THEMES.idle.bg, bg_opa = lvgl.OPA(100),
        border_width = 0, pad_all = 0, radius = 32,
        clip_corner = true,
        align = pos(card_x, card_y),
    })
    enable_watchface_bubble(status_card, true)

    local status_icon = nil
    if type(lvgl.Image) == "function" then
        status_icon = lvgl.Image(status_card, {
            w = layout.icon_w,
            h = layout.icon_h,
            align = pos(layout.icon_x, layout.icon_y),
        })
        if FLAG.SCROLLABLE then status_icon:clear_flag(FLAG.SCROLLABLE) end
        if FLAG.EVENT_BUBBLE then status_icon:add_flag(FLAG.EVENT_BUBBLE) end
        if FLAG.HIDDEN then status_icon:add_flag(FLAG.HIDDEN) end
    end

    local text_col_w = layout.text_col_w
    -- Reserve separate lines for the status and version. English needs
    -- a smaller face to fit "Not Installed" beside the icon on bands.
    local title_font = layout.title_font
    if M.lang == "en" and not xwide then title_font = wide and 26 or 18 end
    local status_title = lvgl.Label(status_card, {
        text_font = make_font(title_font, true),
        text = M.tr("checking"),
        text_color = 0xffffff,
        w = text_col_w, h = layout.sub_y - layout.title_y,
        align = pos(layout.text_x, layout.title_y + math.floor((layout.title_font - title_font) / 2)),
    })
    enable_watchface_bubble(status_title, false)

    local status_sub = lvgl.Label(status_card, {
        text_font = make_font(layout.sub_font, true),
        text = "",
        text_color = STATUS_THEMES.idle.sub,
        w = text_col_w,
        align = pos(layout.text_x, layout.sub_y),
    })
    enable_watchface_bubble(status_sub, false)

    -- Single-line centered HyperOS action rows (#222222).
    local function create_action_row(y, title_text, title_color)
        local row = lvgl.Object(home_page, {
            w = row_w, h = row_h,
            bg_color = 0x222222, bg_opa = lvgl.OPA(100),
            border_width = 0, pad_all = 0, radius = layout.row_radius,
            align = pos(row_x, y),
        })
        enable_watchface_bubble(row, true)
        local title_label = lvgl.Label(row, {
            text_font = make_font(layout.row_font, true),
            text = title_text,
            text_color = title_color,
            align = ALIGN.CENTER or 0,
        })
        enable_watchface_bubble(title_label, false)
        return {
            obj = row,
            title = title_label,
            default_color = title_color,
            enabled = true,
        }
    end

    local install_row = create_action_row(install_y, M.tr("install_canopus"), 0xffffff)
    local clear_row = create_action_row(clear_y, M.tr("clear_env"), 0xff5c5c)
    local log_row = create_action_row(log_y, M.tr("view_logs"), 0xffffff)
    log_row.enabled = false
    log_row.title:set { text_color = 0x666666 }

    -- Confirmation states for destructive / reboot rows (never alter status_card)
    -- and auto-disarm after CLEAR_CONFIRM_MS to prevent stale accidental taps.
    local clear_armed = false
    local clear_timer = nil
    local install_armed = false
    local install_timer = nil
    install_row.label_text = M.tr("install_canopus")
    install_row.confirm_text = nil

    local function cancel_clear_timer()
        if clear_timer then
            local old = clear_timer
            clear_timer = nil
            pcall(old.delete, old)
        end
    end

    local function cancel_install_timer()
        if install_timer then
            local old = install_timer
            install_timer = nil
            pcall(old.delete, old)
        end
    end

    local function sync_install_row()
        local base_color = install_row.confirm_text and 0xffbd44 or install_row.default_color
        install_row.obj:set { bg_color = 0x222222 }
        install_row.title:set {
            text = tostring(install_row.label_text or ""),
            text_color = install_row.enabled and base_color or 0x666666,
        }
    end

    local function disarm_install()
        cancel_install_timer()
        install_armed = false
        sync_install_row()
    end

    local function arm_install()
        cancel_install_timer()
        install_armed = true
        install_row.obj:set { bg_color = 0x3b2316 }
        install_row.title:set {
            text = tostring(install_row.confirm_text or M.tr("tap_again_reboot")),
            text_color = 0xffbd44,
        }
        if type(lvgl.Timer) == "function" then
            local ok, created = pcall(lvgl.Timer, {
                period = CLEAR_CONFIRM_MS,
                repeat_count = 1,
                cb = function()
                    install_timer = nil
                    if install_armed then disarm_install() end
                end,
            })
            if ok and created then install_timer = created end
        end
    end

    local function disarm_clear()
        cancel_clear_timer()
        clear_armed = false
        clear_row.obj:set { bg_color = 0x222222 }
        clear_row.title:set {
            text = M.tr("clear_env"),
            text_color = clear_row.enabled and clear_row.default_color or 0x666666,
        }
    end

    local function arm_clear()
        cancel_clear_timer()
        clear_armed = true
        clear_row.obj:set { bg_color = 0x3b2316 }
        clear_row.title:set { text = M.tr("tap_again_confirm"), text_color = 0xffbd44 }
        if type(lvgl.Timer) == "function" then
            local ok, created = pcall(lvgl.Timer, {
                period = CLEAR_CONFIRM_MS,
                repeat_count = 1,
                cb = function()
                    clear_timer = nil
                    if clear_armed then disarm_clear() end
                end,
            })
            if ok and created then clear_timer = created end
        end
    end

    bind_click(install_row.obj, function()
        if clear_armed then
            disarm_clear()
            return
        end
        if not install_row.enabled then return end
        if install_row.confirm_text then
            if not install_armed then
                arm_install()
                return
            end
            disarm_install()
        end
        if opts.on_install then opts.on_install() end
    end)

    bind_click(clear_row.obj, function()
        if install_armed then
            disarm_install()
            return
        end
        if not clear_row.enabled then return end
        if not clear_armed then
            arm_clear()
            return
        end
        disarm_clear()
        if opts.on_clear then opts.on_clear() end
    end)

    bind_click(status_card, function()
        if clear_armed then disarm_clear() end
        if install_armed then disarm_install() end
    end)

    -- Secondary scrollable log page (KernelSU-style live console).
    local log_page = lvgl.Object(rootbase, {
        w = width, h = height,
        bg_color = 0x000000, bg_opa = lvgl.OPA(100),
        border_width = 0, pad_all = 0, radius = 0,
        align = pos(0, 0),
    })
    if FLAG.SCROLLABLE then log_page:clear_flag(FLAG.SCROLLABLE) end
    if FLAG.HIDDEN then log_page:add_flag(FLAG.HIDDEN) end

    local log_title = create_header(log_page, M.tr("install_logs"), false)

    local scroll_y = layout.scroll_y
    local scroll_h = layout.scroll_h
    local scroll_pad_x = layout.scroll_pad_x
    local log_scroll = lvgl.Object(log_page, {
        w = row_w, h = scroll_h,
        bg_color = 0x121212, bg_opa = lvgl.OPA(100),
        border_width = 0, radius = layout.scroll_radius, clip_corner = true,
        pad_top = 10, pad_bottom = 14,
        pad_left = scroll_pad_x, pad_right = scroll_pad_x,
        pad_row = 4,
        align = pos(row_x, scroll_y),
        flex = {
            flex_direction = "column",
            flex_wrap = "nowrap",
            justify_content = "flex-start",
            align_items = "flex-start",
        },
    })
    if FLAG.SCROLLABLE then log_scroll:add_flag(FLAG.SCROLLABLE) end
    for _, name in ipairs({ "SCROLL_CHAIN", "SCROLL_CHAIN_VER", "SCROLL_CHAIN_HOR",
                            "EVENT_BUBBLE", "GESTURE_BUBBLE" }) do
        if FLAG[name] then log_scroll:clear_flag(FLAG[name]) end
    end

    local back_w = layout.back_w
    local back_h = layout.back_h
    local back_y = layout.back_y
    local log_back_btn = lvgl.Object(log_page, {
        w = back_w, h = back_h,
        bg_color = 0x222222, bg_opa = lvgl.OPA(100),
        border_width = 0, pad_all = 0, radius = math.floor(back_h / 2),
        align = pos(math.floor((width - back_w) / 2), back_y),
    })
    if FLAG.SCROLLABLE then log_back_btn:clear_flag(FLAG.SCROLLABLE) end
    if FLAG.CLICKABLE then log_back_btn:add_flag(FLAG.CLICKABLE) end
    local log_back_label = lvgl.Label(log_back_btn, {
        text_font = make_font(layout.back_font, true),
        text = M.tr("back"),
        text_color = 0xffffff,
        align = ALIGN.CENTER or 0,
    })
    if FLAG.SCROLLABLE then log_back_label:clear_flag(FLAG.SCROLLABLE) end

    local log_lines = {}
    local log_busy = false
    local log_has_entries = false
    local log_font = make_font(layout.log_font, false)
    local log_inner_w = row_w - scroll_pad_x * 2

    local function show_home()
        if FLAG.HIDDEN then
            log_page:add_flag(FLAG.HIDDEN)
            home_page:clear_flag(FLAG.HIDDEN)
        end
    end

    local function show_log(title_text)
        if title_text then log_title:set { text = tostring(title_text) } end
        if FLAG.HIDDEN then
            home_page:add_flag(FLAG.HIDDEN)
            log_page:clear_flag(FLAG.HIDDEN)
        end
    end

    bind_click(log_back_btn, function()
        if log_busy then return end
        show_home()
    end)

    bind_click(log_row.obj, function()
        if clear_armed then
            disarm_clear()
            return
        end
        if install_armed then
            disarm_install()
            return
        end
        if log_row.enabled and log_has_entries then show_log() end
    end)

    local function sync_log_row()
        local active = log_row.enabled and log_has_entries
        log_row.title:set { text_color = active and log_row.default_color or 0x666666 }
    end

    local delete_callbacks = { cancel_clear_timer, cancel_install_timer }
    if EVENT.DELETE and rootbase.onevent then
        rootbase:onevent(EVENT.DELETE, function()
            for i = 1, #delete_callbacks do
                pcall(delete_callbacks[i])
            end
        end)
    end

    local api = {
        rootbase = rootbase,
        wide = wide,
        tr = M.tr,
        refresh_lang = function()
            local prev = M.lang
            local cur = M.refresh_lang()
            if cur ~= prev then
                clear_row.title:set { text = M.tr("clear_env") }
                log_row.title:set { text = M.tr("view_logs") }
            end
            return cur
        end,
    }

    function api.set_status(kind, title_text, sub_text)
        local theme = STATUS_THEMES[kind] or STATUS_THEMES.idle
        status_card:set { bg_color = theme.bg }
        status_title:set { text = tostring(title_text or "") }
        status_sub:set { text = tostring(sub_text or ""), text_color = theme.sub }
        if status_icon then
            if theme.asset then
                status_icon:set_src(script_path .. theme.asset)
                if FLAG.HIDDEN then status_icon:clear_flag(FLAG.HIDDEN) end
            else
                if FLAG.HIDDEN then status_icon:add_flag(FLAG.HIDDEN) end
            end
        end
    end

    function api.set_install_row(title_text, enabled, confirm_text)
        if title_text then install_row.label_text = tostring(title_text) end
        if enabled ~= nil then
            install_row.enabled = enabled and true or false
        end
        install_row.confirm_text = confirm_text or nil
        if install_armed and (not install_row.enabled or not install_row.confirm_text) then
            disarm_install()
        elseif not install_armed then
            sync_install_row()
        end
    end

    function api.set_clear_enabled(enabled)
        clear_row.enabled = enabled and true or false
        if not clear_row.enabled and clear_armed then
            disarm_clear()
        elseif not clear_armed then
            clear_row.obj:set { bg_color = 0x222222 }
            clear_row.title:set {
                text = M.tr("clear_env"),
                text_color = clear_row.enabled and clear_row.default_color or 0x666666,
            }
        end
    end

    function api.set_log_enabled(enabled)
        log_row.enabled = enabled and true or false
        sync_log_row()
    end

    function api.open_log(title_text, reset)
        if clear_armed then disarm_clear() end
        if install_armed then disarm_install() end
        if reset then
            for i = 1, #log_lines do
                if log_lines[i].delete then pcall(log_lines[i].delete, log_lines[i]) end
            end
            log_lines = {}
            log_has_entries = false
            sync_log_row()
        end
        show_log(title_text)
    end

    function api.set_log_title(title_text)
        log_title:set { text = tostring(title_text or "") }
    end

    function api.set_log_busy(busy)
        log_busy = busy and true or false
        if log_busy then
            log_back_btn:set { bg_color = 0x1a1a1a }
            log_back_label:set { text = M.tr("running_do_not_sleep"), text_color = 0x777777 }
            if FLAG.CLICKABLE then log_back_btn:clear_flag(FLAG.CLICKABLE) end
        else
            log_back_btn:set { bg_color = 0x222222 }
            log_back_label:set { text = M.tr("back_home"), text_color = 0xffffff }
            if FLAG.CLICKABLE then log_back_btn:add_flag(FLAG.CLICKABLE) end
        end
    end

    function api.append_log(text, level)
        local style = LOG_STYLES[level or "raw"] or LOG_STYLES.raw
        local line = lvgl.Label(log_scroll, {
            w = log_inner_w,
            text_font = log_font,
            text = style.prefix .. tostring(text or ""),
            text_color = style.color,
        })
        if FLAG.SCROLLABLE then line:clear_flag(FLAG.SCROLLABLE) end
        log_lines[#log_lines + 1] = line
        log_has_entries = true
        sync_log_row()
        if line.scroll_to_view then pcall(line.scroll_to_view, line, false) end
    end

    function api.has_logs()
        return log_has_entries
    end

    function api.on_delete(fn)
        if type(fn) == "function" then
            delete_callbacks[#delete_callbacks + 1] = fn
        end
    end

    -- Subscribe to firmware dataman clock feeds so the top status bar stays in sync.
    -- Firmware dataman_update_cb delivers float feeds as Q24.8 fixed-point integers
    -- ((int_part << 8) | round(frac * 256)) and 0x7fffffff when invalid.
    local function decode_dataman_clock(val, max_val)
        local n = tonumber(val)
        if not n or n < 0 or n == 0x7fffffff then return nil end
        local decoded = math.floor(n / 256)
        if decoded > max_val then return nil end
        return decoded
    end

    local ok_dm, dataman = pcall(require, "dataman")
    if ok_dm and type(dataman) == "table" and type(dataman.subscribe) == "function" then
        pcall(dataman.subscribe, "timeHour", rootbase, function(_, val)
            local h = decode_dataman_clock(val, 23)
            if h then
                clock_hour = h
                refresh_clocks()
            end
        end)
        pcall(dataman.subscribe, "timeMinute", rootbase, function(_, val)
            local m = decode_dataman_clock(val, 59)
            if m then
                clock_min = m
                refresh_clocks()
            end
        end)
    end

    return api
end
    return M
end)()

-- Upstream's maintained installer state machine, adapted to the Band 9 face.
local function primary_label()
    if primary_mode == "open" then return ui.tr("open_canopus") end
    if primary_mode == "reboot_update" then return ui.tr("reboot_to_update") end
    if primary_mode == "reboot" then return ui.tr("reboot_device") end
    if primary_mode == "update_ready" then return ui.tr("complete_update") end
    return ui.tr("install_canopus")
end

local function primary_confirm_text()
    if primary_mode == "reboot_update" or primary_mode == "reboot" then
        return ui.tr("tap_again_reboot")
    end
    return nil
end

function update_rows()
    local ready = operation == nil and resources_available
    ui.set_install_row(primary_label(), ready and primary_mode ~= "disabled", primary_confirm_text())
    ui.set_clear_enabled(ready)
    ui.set_log_enabled(ready)
end

local function click_install()
    if operation or not resources_available or primary_mode == "disabled" then return end
    if primary_mode == "open" then
        local opened, open_error = execute_step(CMD_OPEN_MANAGER, 0)
        if not opened then
            ui.set_status("err", ui.tr("open_failed"), tostring(open_error))
        end
        return
    end
    if primary_mode == "reboot_update" then
        -- The Supervisor in RAM is a different build. Stage what can be
        -- staged, reboot, then the next page load sees update_ready.
        ui.open_log(ui.tr("preparing_update"), true)
        if ui.set_log_busy ~= nil then ui.set_log_busy(true) end
        ui.append_log("Canopus " .. VERSION_LABEL, "dim")
        ui.append_log(ui.tr("update_old_running"), "warn")
        local staged, stage_error = pcall(function()
            local icon_ok, icon_error = stage_manager_icon()
            if not icon_ok then error(tostring(icon_error), 0) end
            stage_i18n_file()
        end)
        if not staged then
            if ui.set_log_busy ~= nil then ui.set_log_busy(false) end
            ui.set_status("err", ui.tr("exec_failed"), tostring(stage_error))
            return
        end
        ui.set_log_title(ui.tr("rebooting_title"))
        ui.append_log(ui.tr("update_rebooting"), "warn")
        ui.set_status("warn", ui.tr("rebooting_title"), ui.tr("sub_reboot_update"))
        run("reboot")
        if ui.set_log_busy ~= nil then ui.set_log_busy(false) end
        ui.append_log(ui.tr("update_reboot_manual"), "warn")
        return
    end
    if primary_mode == "reboot" then
        ui.open_log(ui.tr("rebooting_title"), true)
        if ui.set_log_busy ~= nil then ui.set_log_busy(true) end
        ui.append_log("Canopus " .. VERSION_LABEL, "dim")
        ui.set_status("warn", ui.tr("rebooting_title"), ui.tr("need_reboot"))
        run("reboot")
        if ui.set_log_busy ~= nil then ui.set_log_busy(false) end
        ui.append_log(ui.tr("update_reboot_manual"), "warn")
        return
    end
    module_warning = nil
    operation = "run"
    update_rows()
    local ok, message = pcall(run_installer)
    if not ok then
        operation = nil
        ui.set_status("err", ui.tr("exec_failed"), ui.tr("check_logs"))
        ui.append_log(tostring(message), "err")
        update_rows()
    elseif not run_active then
        -- run_installer returned without starting the step timer (a guard or
        -- a load failure): re-enable the rows instead of leaving them busy.
        operation = nil
        update_rows()
    end
end

local function click_clear()
    if operation ~= nil or run_active then
        ui.set_status("warn", ui.tr("status_running"), ui.tr("need_reboot"))
        return
    end
    ui.open_log(ui.tr("clearing"), true)
    if ui.set_log_busy ~= nil then ui.set_log_busy(true) end
    ui.append_log("Canopus " .. VERSION_LABEL, "dim")
    ui.append_log(ui.tr("op_clear_data"), "dim")
    ui.append_log(ui.tr("removing_data"))
    local ok, message = pcall(function()
        -- Band 9 NSH's `rm` applet takes `-r`, not GNU's combined `-rf`
        -- (upstream's installer uses this exact form on every family).
        if not run("rm -r /data/canopus") then
            error(ui.tr("clear_cmd_failed"), 0)
        end
    end)
    if ui.set_log_busy ~= nil then ui.set_log_busy(false) end
    if not ok then
        ui.set_log_title(ui.tr("clear_failed_title"))
        ui.append_log(tostring(message), "err")
        ui.append_log(ui.tr("check_logs"), "warn")
        ui.set_status("err", ui.tr("clear_failed_title"), tostring(message))
        update_rows()
        return
    end
    ui.set_log_title(ui.tr("clear_done_title"))
    ui.append_log(ui.tr("data_removed"), "ok")
    if supervisor_present() then
        primary_mode = "reboot"
        ui.append_log(ui.tr("cleared_reboot_msg"), "warn")
        ui.set_status("warn", ui.tr("need_reboot"), ui.tr("env_cleared"))
    else
        primary_mode = "install"
        run_attempted = false
        ui.append_log(ui.tr("cleared_ready_msg"), "ok")
        ui.set_status("ok", ui.tr("clear_done_title"), ui.tr("cleared_ready_msg"))
    end
    update_rows()
end

ui = installer_ui.create(lvgl, {
    title = "Canopus",
    script_path = SCRIPT_PATH,
    on_install = click_install,
    on_clear = click_clear,
})

if not resources_available then
    primary_mode = "disabled"
    ui.set_status("err", ui.tr("fw_unsupported"), ui.tr("res_incomplete"))
    update_rows()
else
    local state = check_runtime_state(supervisor_present(), expected_fp)
    if state == "running" then
        primary_mode = "open"
        ui.set_status("ok", ui.tr("status_running"), VERSION_LABEL)
    elseif state == "update_reboot" then
        primary_mode = "reboot_update"
        ui.set_status("warn", ui.tr("status_reboot_update"), ui.tr("sub_reboot_update"))
    elseif state == "update_ready" then
        primary_mode = "update_ready"
        ui.set_status("idle", ui.tr("status_update_ready"), VERSION_LABEL)
    else
        primary_mode = "install"
        ui.set_status("idle", ui.tr("status_not_installed"), VERSION_LABEL)
    end
    update_rows()
end

ui.on_delete(function()
    stop_step_timer()
    operation = nil
end)

if AUTORUN then
    operation = "run"
    update_rows()
    run_installer()
end
