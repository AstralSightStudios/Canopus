-- Exact n67 resources use Lua-owned memory; no fixed firmware RAM cave.
local M = {}
function M.create(deps)
    local script_path=deps.script_path or SCRIPT_PATH
    local run,read_all,write_all=deps.run,deps.read_all,deps.write_all
    local checkpoint=deps.checkpoint or function() end
    local MODULE_MIN_SIZE,MODULE_MAX_SIZE=512,262144
    local profile,target_id,stage1_resource,stage2_resource,supervisor_resource
    local function select_target(selected)
        local source=read_all(script_path.."canopus_loader_profile-"..selected..".bin","r")
        if type(source)~="string" then return false end
        local chunk=load(source)
        if type(chunk)~="function" then return false end
        local ok,value=pcall(chunk)
        if not ok or type(value)~="table" or value.target_id~=selected or
            value.loader_family~="lua-owned-stage1-stage2" then return false end
        profile,target_id=value,selected
        stage1_resource=script_path.."canopus_stage1-"..target_id..".bin"
        stage2_resource=script_path.."canopus_stage2-"..target_id..".bin"
        supervisor_resource=script_path.."canopus_supervisor-"..target_id..".bin"
        return true
    end
    local function verify_module_file(path)
        if type(io) ~= "table" or type(io.open) ~= "function" then
            return false, "io.open unavailable"
        end
        local file = io.open(path, "rb")
        if not file then return false, "missing exact Band 9 Pro Supervisor" end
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


    return {
        select_target=select_target,resources_ready=resources_ready,
        verify_supervisor=function() return verify_module_file(supervisor_resource) end,
        load_supervisor=function()
            return native_loader.load(profile,stage1_resource,stage2_resource,
                supervisor_resource,run,read_all,write_all,checkpoint)
        end,
        release=native_loader.release,
    }
end
return M
