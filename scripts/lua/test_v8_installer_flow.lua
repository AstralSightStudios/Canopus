-- Execute the generated n67/o66 entries with a UI clock and CPC2 device seam.
local real_io, real_execute = io, os.execute
local family, version, mode = assert(arg[1]), assert(arg[2]), arg[3] or "ok"
local directory = arg[4] or ("watchfaces/canopus-installer-prod/" .. family .. "/")
local objects, timers, calls, files = {}, {}, {}, {}
files["/data/canopus/lang"] = "zh" -- Match the labels asserted below.
local removed, response = 0, nil
local lvgl = {
    FLAG = {SCROLLABLE = 1, CLICKABLE = 2, EVENT_BUBBLE = 4},
    EVENT = {CLICKED = 7, DELETE = 33}, ALIGN = {CENTER = 1},
    OPA = function(v) return v end, Font = function(name, size) return {name, size} end,
    HOR_RES = function() return family == "xiaomi-band-10" and 212 or 336 end,
    VER_RES = function() return family == "xiaomi-band-10" and 520 or 480 end,
}
local methods = {}
function methods:set(props)
    for k,v in pairs(props) do self[k]=v end
    if props.text and self.parent then
        if props.text=="安装 Canopus" or props.text=="打开管理器" then self.parent.test_action="install" end
        if props.text=="清理环境" then self.parent.test_action="clear" end
    end
end
function methods:clear_flag(flag) self.flags[flag] = false end
function methods:add_flag(flag) self.flags[flag] = true end
function methods:onevent(event, callback) self.events[event] = callback end
local function object(parent, props)
    local obj = setmetatable({parent = parent, flags = {}, events = {}}, {__index = methods})
    obj:set(props)
    objects[#objects + 1] = obj
    return obj
end
lvgl.Object = object
lvgl.Label = function(parent, props)
    if props.text == "Run" or props.text == "Clear Env" then parent.button_text = props.text end
    return object(parent, props)
end
function lvgl.Timer(props)
    local timer = {cb = props.cb, active = not props.paused}
    function timer:resume() self.active = true end
    function timer:delete() self.active = false end
    timers[#timers + 1] = timer
    return timer
end
package.loaded.lvgl = lvgl

local function memory_file(path, content, writable)
    return {
        read = function(_, n) return n == "*a" and content or content:sub(1, n) end,
        seek = function(_, where) assert(where == "end"); return #content end,
        close = function() return true end,
        write = function(self, value)
            assert(writable)
            files[path] = value
            return self
        end,
    }
end
io = {}
for k, v in pairs(real_io) do io[k] = v end
io.open = function(path, access_mode)
    if path == "/dev/canopus" then
        if not TEST_RESIDENT then return nil end
        return {
            close = function() return true end,
            read = function(_, n) assert(response and #response == n); return response end,
            write = function(self, request)
                local command = string.unpack("<I4", request, 17)
                local request_id = string.unpack("<I4", request, 21)
                local stage = command == 13 and string.unpack("<I4", request, 37) or nil
                if command == 13 or command == 14 or command == 29 then calls[#calls + 1] = {command, stage} end
                local result = mode == "fail" and #calls == 2 and command ~= 9 and 6 or 5
                local payload = command == 9 and (string.rep("\0", 24)
                    .. string.pack("<i4", -6) .. string.rep("\0", 60)) or ""
                response = string.pack("<I4I2I2I2I2I4I4I4I4I4I4", 0x43504332, 36,
                    1, 2, 0, 36 + #payload, command, request_id, 0, result, #payload) .. payload
                return self
            end,
        }
    end
    if access_mode == "wb" then return memory_file(path, "", true) end
    if files[path] then return memory_file(path, files[path]) end
    if path:sub(1, #directory) == directory then return real_io.open(path, access_mode) end
end
os.execute = function(command)
    if command:match("^getprop ") then
        files["/data/canopus-installer-firmware-version.tmp"] = version .. "\n"
    elseif command:match("^mkdir /data/canopus") then
        return 0
    elseif command == "rm -r /data/canopus" then
        removed = removed + 1
    else
        error("unexpected command: " .. command)
    end
    return 0
end
os.remove = function(path) files[path] = nil; return true end
SCRIPT_PATH = directory
assert(loadfile(directory .. "main.lua"))()

local function drain()
    for _=1,120 do
        for _,timer in ipairs(timers) do if timer.active then timer.cb() end end
    end
end
local function action(kind)
    for _,obj in ipairs(objects) do if obj.test_action==kind then return obj end end
    error("missing action "..kind)
end
local function has_text(text)
    for _,obj in ipairs(objects) do
        if type(obj.text)=="string" and obj.text:find(text,1,true) then return true end
    end
    return false
end
local function click(kind) action(kind).events[lvgl.EVENT.CLICKED]() end
assert(#calls==0,"startup registered applications")
drain()
if mode=="unsupported" then
    assert(has_text("安装包异常") or has_text("固件"))
    click("install");drain();assert(#calls==0)
    print(family.." unsupported firmware: PASS")
    return
end
assert(has_text("未安装"))
local install,clear=action("install"),action("clear")
assert(install.h>=48 and clear.h>=48)
assert(clear.align.y_ofs>=install.align.y_ofs+install.h+8,"action rows overlap")
click("install")
assert(#calls==0,"installation did not yield before its first operation")
if mode=="cancel" then
    objects[1].events[lvgl.EVENT.DELETE]()
    drain();assert(#calls==0,"deleted installer continued registration")
elseif mode=="fail" then
    drain();assert(#calls==2,"installation continued after a critical registration failure")
    assert(has_text("安装失败") and has_text("发布桌面图标"))
else
    drain()
    assert(#calls==5,"wrong registration step count: "..#calls)
    assert(calls[1][1]==13 and calls[1][2]==0)
    assert(calls[2][1]==13 and calls[2][2]==2)
    assert(calls[3][1]==14)
    assert(calls[4][1]==13 and calls[4][2]==1)
    assert(calls[5][1]==13 and calls[5][2]==2)
    assert(has_text("安装完成") and has_text("运行中"))
    click("install");drain()
    assert(#calls==6 and calls[6][1]==29,"installed action did not open Manager")
    click("clear");assert(removed==0 and has_text("再次点击确认"))
    click("clear");assert(removed==0,"clear did not yield")
    drain();assert(removed==1 and has_text("清理完成"))
end
io, os.execute = real_io, real_execute
print(family .. " " .. version .. " " .. mode .. ": PASS")
