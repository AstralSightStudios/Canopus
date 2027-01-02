#!/usr/bin/env python3
"""Read back the P65 .043 Manager face; exercise the bundled native loader with in-memory writes only."""
import struct
import sys
import hashlib
import tempfile
import subprocess
from pathlib import Path
import package_rw6_043_manager as pack


def verify(blob):
    assert b'3.100.031' not in blob
    def word(pos):
        return struct.unpack_from('<I', blob, pos)[0]
    assert word(4) == pack.installer.FACE_VERSION
    assert word(0) == 0x1234a55a and word(16) == 0x800
    assert blob[40:104].rstrip(b'\0') == b'000000000043'
    assert word(28) == 0x200001 and word(32) == word(172)
    assert word(176) == 1 and word(216) == 9
    entry = word(word(180)+8)
    launch = word(entry)
    files = {}
    for i in range(word(216)):
        key, _, pos, size = struct.unpack_from('<IIII', blob, word(220)+16*i)
        assert key == 0x5000000+i and pos+size <= word(32)
        n, length = blob[pos+3], word(pos)&0xffffff
        assert size == 20+n+length
        name = blob[pos+20:pos+20+n].decode('ascii')
        assert name.startswith('lua/') and name not in files
        if key == launch:
            assert name == 'lua/main.lua'
        files[name] = blob[pos+20+n:pos+size]
    assert launch == 0x5000000
    assert files['lua/main.lua'] == pack.installer.render()
    for name in [pack.SUP,pack.META,*pack.ASSETS]:
        assert files['lua/'+name] == (pack.installer.FACE/name).read_bytes(), name
    elf = files['lua/'+pack.SUP]
    assert pack.installer.profile(elf) == files['lua/'+pack.META]
    assert b'3.100.043' in elf and b'd516af0:nx_best1502p_ap' in elf
    p = word(32)
    assert struct.unpack_from('<IHH', blob, p) == (0x410,432,514)
    assert p+12+word(p+8) == len(blob) and word(p+12) == 0x5aa521e0
    assert word(p+16) == ((432*514+1024)<<4)|1
    raw = bytearray()
    i = p+20
    while i < len(blob):
        mode, count = blob[i]>>7, blob[i]&127
        i += 1
        assert count and len(raw)+count <= 223072
        raw.extend(blob[i:i+count] if mode else blob[i:i+1]*count)
        i += count if mode else 1
    assert i == len(blob) and len(raw) == 223072
    print('PASS: layout, preview, 9 files, exact Supervisor:', hashlib.sha256(elf).hexdigest())
    with tempfile.TemporaryDirectory() as work:
        for name, data in files.items():
            Path(work, Path(name).name).write_bytes(data)
        subprocess.run(['lua','-'], cwd=work, check=True, input=r'''
local function read(name)
    local f=io.open(name,'rb')
    if not f then return nil end
    local bytes=f:read('*a'); f:close(); return bytes
end
local source=read('main.lua')
assert(load(source))
local tag=assert(source:match('local CANOPUS_RESOURCE_TAG = "([^"]+)"'))
-- Run the real packaged version detection + preflight, without device I/O.
local preflight=assert(source:match('^(.-)local expected_fp =')) .. '\nreturn firmware_version,resources_available,resource_error'
local function startup(raw, missing)
    local env=setmetatable({SCRIPT_PATH='',print=function() end,require=function() return {} end}, {__index=_G})
    env.os={execute=function(cmd) assert(cmd:find('getprop',1,true));return raw~=nil end,remove=function() end}
    env.io={open=function(path,mode)
        if path=='/data/canopus-p65-043-version.tmp' then
            return {read=function() return raw end,close=function() end}
        end
        if path~=missing and not path:find('/',1,true) then return io.open(path,mode) end
    end}
    return assert(load(preflight,'preflight','t',env))()
end
local v,ok,err=startup('3.100.043\r\n');assert(v=='3.100.043' and ok and err==nil)
assert(select(2,startup(' 3.100.043\0\n')))
assert(not select(2,startup('3.100.031')) and not select(2,startup('3.101.043')))
assert(not select(2,startup(nil)) and not select(2,startup('3.100.043x')))
assert(select(3,startup('3.100.043','canopus_insmod-redmi-watch-6-3.100.043-'..tag..'.bin'))=='CNS1 missing')
assert(select(3,startup('3.100.043','canopus_supervisor-redmi-watch-6-3.100.043-'..tag..'.bin'))=='ELF missing')
print('PASS: packaged preflight, exact version, version read failure and missing resources')
local module=assert(load(source:match('^(.-)local progress =')..'return insmod_loader'))()
local id='redmi-watch-6-3.100.043'
local stored, calls, corrupt=nil,0,false
local loader=module.create({script_path='',resource_tag=tag,read_all=function(path)
    if path=='/data/canopus/supervisor.elf' then return stored end
    local bytes=read(path)
    if corrupt and path=='canopus_supervisor-'..id..'-'..tag..'.bin' then return bytes:sub(2) end
    return bytes
end,write_all=function(path,bytes)
    assert(path=='/data/canopus/supervisor.elf'); stored=bytes; return true
end,run=function(cmd)
    assert(cmd=='insmod /data/canopus/supervisor.elf canopus_supervisor'); calls=calls+1; return true
end})
assert(not loader.select_target('redmi-watch-6-3.100.031'))
assert(not loader.select_target('xiaomi-band-10-pro-3.101.043'))
assert(loader.select_target(id) and loader.resources_ready())
corrupt=true; assert(not loader.load_supervisor() and calls==0)
corrupt=false; assert(loader.load_supervisor() and calls==1)
print('PASS: Lua native loader (mock only); .031, Band 10 Pro and truncated image rejected')
''', text=True)

if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('Do not disable assertions')
    verify(Path(sys.argv[1]).read_bytes())
