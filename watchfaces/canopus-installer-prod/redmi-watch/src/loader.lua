-- Staged NSH mw/exec Supervisor loader for REDMI Watch 6.
local M = {}

function M.create(deps)
    local script_path = deps.script_path or SCRIPT_PATH or ""
    local run = deps.run
    local read_all = deps.read_all
    local write_all = deps.write_all
    local checkpoint = deps.checkpoint or function() end

    local STAGE2_PATH = "/data/canopus/stage2.bin"
    local SUPERVISOR_PATH = "/data/canopus/supervisor.elf"
    local DEVICE_PATH = "/dev/canopus"
    local MODULE_MIN_SIZE = 512
    local MODULE_MAX_SIZE = 262144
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

    local function mpu_rbar_attr(access_attr)
        if access_attr == 0 then return 0x02 end
        if access_attr == 1 or access_attr == 2 then return 0x06 end
        if access_attr == 3 then return 0x03 end
        if access_attr == 4 then return 0x07 end
        return nil
    end

    local function load_profile(selected_target)
        local path = script_path .. "canopus_loader_profile-" .. selected_target .. ".bin"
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
            "mpu_rnr", "mpu_rbar", "mpu_rlar", "mpu_region_count",
            "exec_access_attr", "exec_mem_attr", "rw_access_attr", "cave",
            "cave_result", "stage0_size", "stage0_region", "stage0_exec_size",
        }) do
            if type(value[key]) ~= "number" then return nil end
        end
        -- mpu_sync is optional: BES targets whose configure call already flushes
        -- the region attribute publish no separate sync routine.
        if value.mpu_sync ~= nil and type(value.mpu_sync) ~= "number" then return nil end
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

    local function select_target(selected_target)
        local loaded_profile = load_profile(selected_target)
        if not loaded_profile then return false end
        target_id = selected_target
        profile = loaded_profile
        stage1_resource = script_path .. "canopus_stage1-" .. target_id .. ".bin"
        stage2_resource = script_path .. "canopus_stage2-" .. target_id .. ".bin"
        supervisor_resource = script_path .. "canopus_supervisor-" .. target_id .. ".bin"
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
        -- A profile without a sync routine gets a no-op so every command list
        -- keeps its shape (the BES configure call publishes the attributes).
        if type(profile.mpu_sync) ~= "number" then return "true" end
        return string.format("exec 0x%08x", profile.mpu_sync)
    end

    local function stage0_mpu_release()
        return run_sequence({
            string.format("mw %08x=%08x", profile.mpu_rnr,
                profile.stage0_region),
            string.format("mw %08x=00000000", profile.mpu_rlar),
            mpu_sync_command(),
        })
    end

    local function stage0_exec_with_mpu(address, prefix, keep_region, postfix)
        -- Profiles with stage0_mpu = false keep the cave outside every active MPU
        -- region, where the privileged default map already allows the fetch.
        local use_mpu = profile.stage0_mpu ~= false
        local writable_rbar, executable_rbar, rlar
        if use_mpu then
            writable_rbar, executable_rbar, rlar = stage0_mpu_values()
        end
        local commands = {}
        if prefix then
            for _, command in ipairs(prefix) do
                commands[#commands + 1] = command
            end
        end
        if use_mpu then
            commands[#commands + 1] = string.format("mw %08x=%08x", profile.mpu_rnr,
                profile.stage0_region)
            commands[#commands + 1] = string.format("mw %08x=%08x",
                profile.mpu_rbar, writable_rbar)
            commands[#commands + 1] = string.format("mw %08x=%08x", profile.mpu_rlar, rlar)
            commands[#commands + 1] = string.format("mw %08x=%08x",
                profile.mpu_rbar, executable_rbar)
            commands[#commands + 1] = mpu_sync_command()
        end
        commands[#commands + 1] = string.format("exec 0x%08x", profile.cave + 1)
        if address then
            if use_mpu then
                commands[#commands + 1] = string.format("mw %08x=%08x", profile.mpu_rnr,
                    profile.stage0_region)
                commands[#commands + 1] = string.format("mw %08x=00000000", profile.mpu_rlar)
                commands[#commands + 1] = mpu_sync_command()
            end
            commands[#commands + 1] = string.format("exec 0x%08x", address)
            if postfix then
                for _, command in ipairs(postfix) do
                    commands[#commands + 1] = command
                end
            end
        elseif use_mpu and not keep_region then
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
            0x49034802, 0x4A036008, 0xBF004710,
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
        checkpoint("准备 stage-2 与 Supervisor 文件")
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
        if not write_words(profile.cave, trampoline) then
            release_stage0_region()
            return false, "stage-0 trampoline write failed"
        end
        checkpoint("执行 stage-1 引导载入 Supervisor")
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
        checkpoint("准备 stage-2 与 Supervisor 文件")
        run("mkdir /data/canopus")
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

    return {
        select_target = select_target,
        resources_ready = resources_ready,
        verify_supervisor = function()
            return verify_module_file(supervisor_resource)
        end,
        device_status = function()
            return profile and profile.device_status or nil
        end,
        load_supervisor = load_supervisor,
    }
end

return M
