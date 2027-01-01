local host_execute = os.execute
local fixture = assert(package.loadlib(assert(arg[1]), "luaopen_band11_fixture"))()
local recovery = assert(loadfile(
    "watchfaces/canopus-installer-prod/xiaomi-band-11/src/recover_execute.lua"))()
local native_os, native_io, native_debug = os, io, debug
local native_execute, native_version = os.execute, _VERSION
local registry = debug.getregistry()
local loaded = registry._LOADED
local original_loaded_os = loaded.os
local state_key = "canopus.band11.execute_recovery.v1"
local firmware_version = native_os.getenv('CANOPUS_TEST_BAND11_VERSION') or '4.100.139'
local target_id = 'xiaomi-band-11-' .. firmware_version
local builds = {['4.100.139']='user-4.100.139-cn-202608280000', ['4.100.155']='user-4.100.155-cn-202609041500', ['4.100.179']='user-4.100.179-cn-202609302100', ['4.100.188']='user-4.100.188-cn-202610212330', ['4.100.211']='user-4.100.211-cn-202611301900', ['4.100.230']='user-4.100.230-cn-202612072300'}
local build = assert(builds[firmware_version])
local identity = "ro.build.version=" .. firmware_version .. "\nro.build.id=" .. build .. "\n"
local profile

local function setup(fail, retain_root)
    fixture.reset(fail, retain_root)
    os, io, debug, _VERSION = native_os, {}, native_debug, "Lua 5.4"
    os.execute = nil
    loaded.os = os
    loaded.lvgl = loaded.lvgl or {}
    debug.setmetatable(loaded, nil)
    registry[state_key] = nil
    profile = {
        identity_path = "/etc/build.prop", firmware_version = firmware_version,
        target_id = target_id,
        firmware_build = build, lua_version = "Lua 5.4",
        pmain = fixture.pmain_address - fixture.pmain_address % 2,
        pmain_error_handler = fixture.error_handler_address - fixture.error_handler_address % 2,
        os_execute = fixture.execute_address - fixture.execute_address % 2,
    }
    io.open = function(path, mode)
        assert(path == "/etc/build.prop" and mode == "rb")
        return {read = function(_, size) assert(size == 4097); return identity end,
                close = function() return true end}
    end
end

local function enter(body, root)
    __band11_test_entry = body
    if root == false then
        fixture.pmain("fixture.lua", fixture.loop, nil)
    else
        fixture.pmain("fixture.lua", fixture.loop, fixture.root)
    end
    __band11_test_entry = nil
end

setup()
enter(function()
    local execute, message = recovery.recover(profile)
    assert(execute == fixture.execute, tostring(message))
    assert(os.execute == fixture.execute and loaded.os == os)
    assert(debug.getmetatable(loaded) == nil)
    local root_ok, dataman_ok = fixture.context_ok()
    assert(root_ok and dataman_ok, "recovery corrupted native context")
    local entries, commands = fixture.counts()
    assert(entries == 2 and commands == 0, "recovery executed a command or reentered repeatedly")
    assert(recovery.recover(profile) == execute)
    os.execute = nil
    local again, error = recovery.recover(profile)
    assert(not again and error:match("already attempted"))
    assert(fixture.counts() == 2)
end)

setup(false, true)
enter(function()
    local execute, message = recovery.recover(profile)
    assert(not execute and message:match("^Unexpected pmain arguments"))
    assert(fixture.counts() == 1)
    assert(registry[state_key] == nil)
end, false)

-- A previously initialized loop keeps all three original arguments.
setup(false, true)
enter(function()
    local execute, message = recovery.recover(profile)
    assert(execute == fixture.execute, message)
    local root_ok, dataman_ok = fixture.context_ok()
    assert(root_ok and dataman_ok)
end)

-- Cached-root fallback is restricted to the exact firmware stack signature.
for _, fault in ipairs({"handler", "root", "light_root", "uservalue", "lvgl"}) do
    setup()
    enter(function()
        if fault == "handler" then profile.pmain_error_handler = profile.pmain_error_handler + 2 end
        if fault == "root" then registry.luavgl_key = nil end
        if fault == "light_root" then registry.luavgl_key = fixture.root end
        if fault == "uservalue" then debug.setuservalue(registry.luavgl_key, "unexpected", 1) end
        if fault == "lvgl" then loaded.lvgl = nil end
        local dataman = registry["dataman.meta"]
        local execute, message = recovery.recover(profile)
        assert(not execute and type(message) == "string", fault)
        assert(fixture.counts() == 1 and registry[state_key] == nil, fault)
        assert(registry["dataman.meta"] == dataman, fault)
    end)
end

-- The temporary dataman entry must also disappear if none existed originally.
setup()
enter(function()
    registry["dataman.meta"] = nil
    local execute, message = recovery.recover(profile)
    assert(execute == fixture.execute, message)
    assert(registry["dataman.meta"] == nil)
end)

setup()
local native_tostring = tostring
tostring = function(value)
    return native_tostring(value):gsub("^function:%s*0x", "function: ")
end
enter(function()
    local execute, message = recovery.recover(profile)
    assert(execute == fixture.execute, message)
end)
tostring = native_tostring

for _, fault in ipairs({"identity", "duplicate", "large", "read", "close",
    "version", "debug", "frame", "metatable", "registry", "address", "init"}) do
    setup(fault == "init")
    local saved_identity = identity
    if fault == "identity" then identity = "ro.build.version=4.100.138\nro.build.id=" .. build .. "\n" end
    if fault == "duplicate" then identity = identity .. "ro.build.version=" .. firmware_version .. "\n" end
    if fault == "large" then identity = string.rep("x", 4097) end
    if fault == "read" then io.open = function() error("denied") end end
    if fault == "close" then io.open = function()
        return {read = function() return identity end, close = function() return nil end}
    end end
    if fault == "version" then _VERSION = "Lua 5.3" end
    if fault == "debug" then debug = nil end
    if fault == "frame" then profile.pmain = profile.pmain + 2 end
    if fault == "address" then profile.os_execute = profile.os_execute + 2 end
    enter(function()
        local meta = fault == "metatable" and {} or nil
        if meta then native_debug.setmetatable(loaded, meta) end
        if fault == "registry" then loaded.os = {} end
        local before = loaded.os
        local execute, message = recovery.recover(profile)
        assert(execute == nil and type(message) == "string", fault)
        assert(os.execute == nil and loaded.os == before, fault .. " changed os")
        assert(native_debug.getmetatable(loaded) == meta, fault .. " changed metatable")
        local entries, commands = fixture.counts()
        assert(entries == ((fault == "address" or fault == "init") and 2 or 1), fault)
        assert(commands == 0, fault .. " executed a command")
        local root_ok, dataman_ok = fixture.context_ok()
        assert(root_ok and dataman_ok, fault .. " changed native context")
    end)
    identity = saved_identity
end

os, io, debug, _VERSION = native_os, native_io, native_debug, native_version
os.execute = native_execute
debug.setmetatable(loaded, nil)
loaded.os = original_loaded_os
registry[state_key] = nil
print("Band 11 recovery: native C-frame success/failures and registry cleanup passed (" .. _VERSION .. ")")
