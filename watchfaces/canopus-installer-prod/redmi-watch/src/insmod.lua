-- P65 stock modlib uses the ELF entry, not the child-module init array.
local M = {}
function M.supports(id)
    return id == "redmi-watch-6-3.100.031" or id == "redmi-watch-6-3.100.043"
end
local path = "/data/canopus/supervisor.elf"

local function crc32(data)
    local crc = 0xffffffff
    for i = 1, #data do
        crc = crc ~ data:byte(i)
        for _ = 1, 8 do crc = (crc >> 1) ~ (0xedb88320 & -(crc & 1)) end
    end
    return (~crc) & 0xffffffff
end

function M.create(deps)
    local resource, size, entry, checksum
    local function select_target(id)
        resource, size, entry, checksum = nil, nil, nil, nil
        if not M.supports(id) then return false end
        local meta = deps.read_all(deps.script_path .. "canopus_insmod-" .. id .. ".bin")
        if not meta or meta:sub(1, 4) ~= "CNS1" or meta:sub(17) ~= id then return false end
        size, entry, checksum = string.unpack("<I4I4I4", meta, 5)
        if size < 512 or size > 139264 or entry % 2 ~= 1 or entry >= size then return false end
        resource = deps.script_path .. "canopus_supervisor-" .. id .. ".bin"
        return true
    end

    local function verify_supervisor()
        local elf = deps.read_all(resource)
        if not elf or #elf ~= size or elf:sub(1, 7) ~= "\127ELF\1\1\1"
            or elf:sub(17, 20) ~= "\1\0\40\0" or string.unpack("<I4", elf, 25) ~= entry
            or crc32(elf) ~= checksum then
            return false, "Supervisor ELF verification failed"
        end
        return true
    end

    local function load_supervisor()
        local elf = deps.read_all(resource)
        if not elf or #elf ~= size or crc32(elf) ~= checksum then
            return false, "Supervisor resource changed"
        end
        if not deps.write_all(path, elf) or deps.read_all(path) ~= elf then
            return false, "Supervisor readback failed"
        end
        if not deps.run("insmod " .. path .. " canopus_supervisor") then
            return false, "insmod failed"
        end
        return true
    end

    return {
        select_target = select_target,
        resources_ready = verify_supervisor,
        verify_supervisor = verify_supervisor,
        load_supervisor = load_supervisor,
    }
end

return M
