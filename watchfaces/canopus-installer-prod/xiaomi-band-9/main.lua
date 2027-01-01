-- Production Canopus installer for Xiaomi Band 9 (192x490, LuaLVGL v8).
--
-- Run performs, in order:
--   NSH mw/exec stage-1 -> stage-2 -> Supervisor constructor
--   -> apply restored boot intents -> INSTALL 0 -> 1 -> 2.
-- Loading happens only after the explicit Run click. After the Supervisor is
-- available, the fixed registration sequence is issued directly from that click;
-- this page has no external scheduling dependency.

local lvgl = require("lvgl")

local TARGET_ID = "xiaomi-band-9-3.1.32"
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
local status
local run_phase = 1
local run_active = false
local run_attempted = false
local clear_armed = false
local reboot_armed = false
local primary_mode = "install"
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

local function detect_lang()
    if type(io) ~= "table" or type(io.open) ~= "function" then return "en" end
    local function norm_tag(s)
        if type(s) ~= "string" then return nil end
        local t = s:match("^%s*([A-Za-z][A-Za-z_%-]*)")
        if not t then return nil end
        local low = t:lower()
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
    local f = io.open("/data/canopus/lang", "rb")
    if f then
        local d = f:read("*a"); f:close()
        local lang = norm_tag(d)
        if lang then return lang end
    end
    f = io.open("/data/persist.db", "rb")
    if f then
        local carry, last_tag = "", nil
        while true do
            local chunk = f:read(4096)
            if type(chunk) ~= "string" or #chunk == 0 then break end
            local buf = carry .. chunk
            local pos = 1
            while true do
                local s, e = buf:find("persist.locale", pos, true)
                if not s then break end
                local win = buf:sub(e + 1, e + 64)
                local tag = win:match("([a-z][a-z]_[A-Z][A-Z])") or
                            win:match("([a-z][a-z]%-[A-Za-z][A-Za-z%-]*)")
                if tag then last_tag = tag end
                pos = e + 1
            end
            carry = (#buf > 96) and buf:sub(-96) or buf
        end
        f:close()
        local lang = norm_tag(last_tag)
        if lang then return lang end
    end
    return "en"
end

local LANG = detect_lang()
local ERROR_HINTS_MAP = {
    zh = {
        [-21] = "内存不足：模块镜像过大，请缩小模块体积",
        [-22] = "模块启动失败，已自动回退到上一版本",
        [-25] = "模块连续崩溃，已被安全隔离并停用",
        [-11] = "注册表数据异常，已自动保护",
        [-6]  = "模块加载失败，请检查模块与设备固件是否兼容",
    },
    tw = {
        [-21] = "記憶體不足：模組映像過大，請縮小模組體積",
        [-22] = "模組啟動失敗，已自動還原到上一版本",
        [-25] = "模組連續崩潰，已被安全隔離並停用",
        [-11] = "註冊表資料異常，已自動保護",
        [-6]  = "模組載入失敗，請檢查模組與裝置韌體是否相容",
    },
    ja = {
        [-21] = "メモリ不足：モジュールイメージが大きすぎます",
        [-22] = "起動失敗のため前のバージョンへ戻しました",
        [-25] = "連続クラッシュのためモジュールを無効化しました",
        [-11] = "レジストリ異常を検出し自動保護しました",
        [-6]  = "読込失敗、FW との互換性を確認してください",
    },
    en = {
        [-21] = "Out of memory: module image too large",
        [-22] = "Module failed to start, rolled back",
        [-25] = "Module crash-looped and was disabled",
        [-11] = "Registry corrupted, protected automatically",
        [-6]  = "Module load failed; check firmware compatibility",
    },
}
local ERROR_HINTS = ERROR_HINTS_MAP[LANG] or ERROR_HINTS_MAP.en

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
      progress = "Registering Manager..." },
    { command = CMD_INSTALL, arg0 = 2,
      progress = "Publishing Launcher entries..." },
    { command = CMD_RESTORE_AFTER_BOOT, arg0 = 0,
      progress = "Loading enabled modules..." },
    { command = CMD_INSTALL, arg0 = 1,
      progress = "Registering module apps..." },
    { command = CMD_INSTALL, arg0 = 2,
      progress = "Updating application list..." },
    { command = CMD_OPEN_MANAGER, arg0 = 0,
      progress = "Opening Manager..." },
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
            finish_run(false, "Run failed: " .. tostring(message)
                .. "\nReboot before retrying.")
            return false
        end
    end
    run_phase = #steps + 1
    finish_run(true, "Run completed")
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
    flex = {
        flex_direction = "row",
        flex_wrap = "wrap",
        justify_content = "center",
        align_items = "center",
        align_content = "center",
    },
})
root:clear_flag(lvgl.FLAG.SCROLLABLE)
if lvgl.FLAG.EVENT_BUBBLE then root:add_flag(lvgl.FLAG.EVENT_BUBBLE) end

local title = lvgl.Label(root, {
    text_font = lvgl.Font("MiSans-Regular", 18),
    text = "Canopus Installer",
    text_color = '#eee',
    w = 176,
    h = 40,
    align = lvgl.ALIGN.CENTER,
})
if lvgl.FLAG.EVENT_BUBBLE then title:add_flag(lvgl.FLAG.EVENT_BUBBLE) end

status = lvgl.Label(root, {
    text_font = lvgl.Font("MiSans-Regular", 14),
    text = "Loading installer...",
    text_color = '#bfd9ff',
    bg_color = 0,
    bg_opa = 0,
    pad_all = 4,
    w = 176,
    h = 246,
})
if lvgl.FLAG.EVENT_BUBBLE then status:add_flag(lvgl.FLAG.EVENT_BUBBLE) end

local resources_available = select_target() and resources_ready()
if not resources_available then
    set_status("Installer resources unavailable", '#ff9a9a')
    return
end

local UI_STRINGS_MAP = {
    zh = {
        btn_install = "安装 Canopus",
        btn_open = "打开 Canopus",
        btn_reboot_update = "重启并更新",
        btn_reboot = "重启设备",
        btn_finish_update = "完成更新",
        btn_confirm_reboot = "再次点击重启",
        msg_ready = "就绪，点击下方安装",
        msg_running = "Canopus 运行中",
        msg_update_reboot = "检测到旧版 Canopus 正在运行，需重启设备后再激活新版。\n点击下方重启，重启后回到本表盘点击「完成更新」。",
        msg_update_ready = "检测到已安装旧版数据，点击「完成更新」激活新版。",
        msg_confirm_reboot = "再次点击按钮将立即重启设备",
        msg_rebooting = "正在重启设备...\n重启后请回到本表盘点击「完成更新」。",
        msg_reboot_manual = "未能自动重启，请前往 设置 → 系统操作 → 重启，重启后回到本表盘完成更新。",
    },
    tw = {
        btn_install = "安裝 Canopus",
        btn_open = "開啟 Canopus",
        btn_reboot_update = "重啟並更新",
        btn_reboot = "重啟裝置",
        btn_finish_update = "完成更新",
        btn_confirm_reboot = "再次點擊重啟",
        msg_ready = "就緒，點擊下方安裝",
        msg_running = "Canopus 運行中",
        msg_update_reboot = "偵測到舊版 Canopus 正在運行，需重啟裝置後再啟用新版。\n點擊下方重啟，重啟後回到本錶盤點擊「完成更新」。",
        msg_update_ready = "偵測到已安裝舊版資料，點擊「完成更新」啟用新版。",
        msg_confirm_reboot = "再次點擊按鈕將立即重啟裝置",
        msg_rebooting = "正在重啟裝置...\n重啟後請回到本錶盤點擊「完成更新」。",
        msg_reboot_manual = "未能自動重啟，請前往 設定 → 系統操作 → 重啟，重啟後回到本錶盤完成更新。",
    },
    ja = {
        btn_install = "Canopus 導入",
        btn_open = "Canopus を開く",
        btn_reboot_update = "再起動して更新",
        btn_reboot = "再起動する",
        btn_finish_update = "更新を完了",
        btn_confirm_reboot = "もう一度で再起動",
        msg_ready = "準備完了",
        msg_running = "Canopus 稼働中",
        msg_update_reboot = "旧版が稼働中のため、再起動後に新版を有効化してください。\n再起動後この文字盤で「更新を完了」をタップ。",
        msg_update_ready = "更新待機中。「更新を完了」をタップしてください。",
        msg_confirm_reboot = "もう一度タップすると再起動します",
        msg_rebooting = "再起動中...\n起動後にこの文字盤で「更新を完了」をタップ。",
        msg_reboot_manual = "自動再起動できません。設定→システム→再起動 後に戻ってください。",
    },
    en = {
        btn_install = "Run",
        btn_open = "Open Canopus",
        btn_reboot_update = "Reboot Update",
        btn_reboot = "Reboot Device",
        btn_finish_update = "Finish Update",
        btn_confirm_reboot = "Confirm Reboot",
        msg_ready = "Ready",
        msg_running = "Canopus running",
        msg_update_reboot = "Older Canopus is running in RAM.\nReboot first, then return here and tap 'Finish Update'.",
        msg_update_ready = "Update ready. Tap 'Finish Update' to activate.",
        msg_confirm_reboot = "Tap again to reboot device",
        msg_rebooting = "Rebooting...\nAfter reboot, return here and tap 'Finish Update'.",
        msg_reboot_manual = "Auto-reboot unavailable. Reboot via Settings -> System -> Reboot, then return here.",
    },
}
local UI_STR = UI_STRINGS_MAP[LANG] or UI_STRINGS_MAP.en

local function make_button(text, color, on_clicked)
    local button = lvgl.Object(root, {
        w = 164,
        h = 48,
        bg_color = color,
        bg_opa = lvgl.OPA(100),
    })
    button:clear_flag(lvgl.FLAG.SCROLLABLE)
    button:add_flag(lvgl.FLAG.CLICKABLE)
    if lvgl.FLAG.EVENT_BUBBLE then button:add_flag(lvgl.FLAG.EVENT_BUBBLE) end
    local label = lvgl.Label(button, {
        text_font = lvgl.Font("MiSans-Regular", 16),
        text = text,
        text_color = '#eee',
        align = lvgl.ALIGN.CENTER,
    })
    button:onevent(lvgl.EVENT.CLICKED, function(obj, code)
        local ok, message = pcall(on_clicked)
        if not ok then set_status("Error: " .. tostring(message), '#ff9a9a') end
    end)
    return button, label
end

expected_fp = supervisor_fingerprint(target_id, supervisor_resource)

local run_button, run_button_label

local function sync_primary_button()
    if primary_mode == "open" then
        run_button:set { bg_color = '#14508a' }
        run_button_label:set { text = UI_STR.btn_open }
    elseif primary_mode == "reboot_update" then
        run_button:set { bg_color = '#9a5a14' }
        run_button_label:set { text = reboot_armed and UI_STR.btn_confirm_reboot or UI_STR.btn_reboot_update }
    elseif primary_mode == "reboot" then
        run_button:set { bg_color = '#9a5a14' }
        run_button_label:set { text = reboot_armed and UI_STR.btn_confirm_reboot or UI_STR.btn_reboot }
    elseif primary_mode == "update_ready" then
        run_button:set { bg_color = '#14508a' }
        run_button_label:set { text = UI_STR.btn_finish_update }
    else
        run_button:set { bg_color = '#14508a' }
        run_button_label:set { text = UI_STR.btn_install }
    end
end

local function stage_i18n_file()
    local src = read_all(SCRIPT_PATH .. "canopus_i18n.bin", "rb")
    if type(src) == "string" and #src >= 12 and read_all("/data/canopus/i18n.bin", "rb") ~= src then
        local f = io.open("/data/canopus/i18n.bin", "wb")
        if f then f:write(src); f:close() end
    end
end

local function run_installer()
    clear_armed = false
    if primary_mode == "reboot_update" or primary_mode == "reboot" then
        if not reboot_armed then
            reboot_armed = true
            sync_primary_button()
            set_status(UI_STR.msg_confirm_reboot, '#ffd27a')
            return
        end
        reboot_armed = false
        sync_primary_button()
        if primary_mode == "reboot_update" then
            pcall(stage_manager_icon)
            pcall(stage_i18n_file)
        end
        set_status(UI_STR.msg_rebooting, '#ffd27a')
        run("reboot")
        set_status(UI_STR.msg_reboot_manual, '#ffd27a')
        return
    end
    reboot_armed = false
    if profile.device_status == "DEVICE_REJECTED" then
        set_status("LOAD blocked: stage-0 candidate rejected\n"
            .. "Select a replacement candidate before testing.", '#ff9a9a')
        return
    end
    if primary_mode == "open" or run_attempted then
        -- The Supervisor stays resident across page switches, so Run doubles
        -- as "open the Manager" once the install has run: 3.1.32 finishes
        -- every page ten seconds after the screen sleeps, and the page
        -- manager drops an app when its last page finishes, so OPEN_MANAGER
        -- has to re-register the Manager app before pushing its page.
        if supervisor_present() then
            local opened, open_error = execute_step(CMD_OPEN_MANAGER, 0)
            set_status(opened and "Manager opened"
                or ("Open failed: " .. tostring(open_error)),
                opened and '#8ff0a4' or '#ff9a9a')
        else
            set_status("Run can only be used once; reboot before retrying")
        end
        return
    end
    run_attempted = true
    local valid, validation_error = verify_module_file(supervisor_resource)
    if not valid then
        set_status("LOAD failed: " .. tostring(validation_error), '#ff9a9a')
        return
    end
    local icon_ok, icon_error = stage_manager_icon()
    if not icon_ok then
        set_status("Run failed: " .. tostring(icon_error), '#ff9a9a')
        return
    end
    stage_i18n_file()
    if not supervisor_present() then
        set_status("Loading supervisor with mw/exec...")
        local loaded, load_error = load_supervisor()
        if not loaded or not supervisor_present() then
            set_status("LOAD failed: " .. tostring(load_error or "no /dev/canopus")
                .. "\nReboot before retrying.", '#ff9a9a')
            return
        end
        if expected_fp then write_all(LOADED_SUPERVISOR_ID_PATH, expected_fp .. "\n") end
    end
    run_phase = 1
    set_status("Supervisor loaded; installing...")
    if run_all_steps() then
        primary_mode = "open"
        sync_primary_button()
    end
end

run_button, run_button_label = make_button(UI_STR.btn_install, '#14508a', run_installer)

make_button("Clear Env", '#8a1f14', function()
    reboot_armed = false
    sync_primary_button()
    if run_active then
        clear_armed = false
        set_status("Run is in progress; reboot before clearing")
        return
    end
    if not clear_armed then
        clear_armed = true
        set_status("Click again to clear", '#ffd27a')
        return
    end
    clear_armed = false
    if run("rm -r /data/canopus") then
        if supervisor_present() then
            primary_mode = "reboot"
            sync_primary_button()
            set_status("Environment cleared; reboot before Run", '#ffd27a')
        else
            primary_mode = "install"
            run_attempted = false
            sync_primary_button()
            set_status("Environment cleared; ready", '#8ff0a4')
        end
    else
        set_status("Clear Env failed", '#ff9a9a')
    end
end)

do
    local state = check_runtime_state(supervisor_present(), expected_fp)
    if state == "running" then
        primary_mode = "open"
        set_status(UI_STR.msg_running, '#8ff0a4')
    elseif state == "update_reboot" then
        primary_mode = "reboot_update"
        set_status(UI_STR.msg_update_reboot, '#ffd27a')
    elseif state == "update_ready" then
        primary_mode = "update_ready"
        set_status(UI_STR.msg_update_ready, '#bfd9ff')
    else
        primary_mode = "install"
        set_status(UI_STR.msg_ready, '#bfd9ff')
    end
    sync_primary_button()
end

if AUTORUN then
    run_installer()
end
