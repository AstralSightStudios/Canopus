"""Run n67's built ARM stages with modeled VFS/allocators and ctor handoff.

The real cache leaves and relocation loader execute. The Supervisor ctor is a
separate seam: this test verifies its mailbox handoff, not the device UI.
"""
import ctypes
import hashlib
import importlib.util
import os
from pathlib import Path
import struct
import tomllib
import unittest
ROOT = Path(__file__).resolve().parents[2]
TARGET = 'xiaomi-band-9-pro-3.1.190'

class N67OwnedLoaderTests(unittest.TestCase):
    def test_stages_preserve_firmware_ram_and_release_temporary_memory(self):
        firmware = os.environ.get('CANOPUS_N67_FIRMWARE')
        if not firmware:
            self.skipTest('Exact n67 firmware is required')
        import unicorn as un
        from unicorn import arm_const as r
        fw = Path(firmware).read_bytes()
        self.assertEqual(hashlib.sha256(fw).hexdigest(),
                         '3e264bc267431ec71843cc7c2e4acd928b9280ea39ee1cd888636adcebabf82f')
        profile = tomllib.loads((ROOT / 'targets' / TARGET / 'loader/owned.toml').read_text())['addresses']
        resources = ROOT / 'watchfaces/canopus-installer-prod/xiaomi-band-9-pro'
        files = {f'/data/canopus/{name}': (resources / f'canopus_{kind}-{TARGET}.bin').read_bytes()
                 for name, kind in [('stage2.bin','stage2'), ('supervisor.elf','supervisor')]}
        spec = importlib.util.spec_from_file_location('n67_elf', ROOT / 'tests/hook/test_thumb.py')
        elf = importlib.util.module_from_spec(spec); spec.loader.exec_module(elf)
        _, _, symbols = elf.load_elf(ROOT / 'watchfaces/canopus-installer/build' / TARGET / 'canopus_supervisor.elf')
        u = un.Uc(un.UC_ARCH_ARM, un.UC_MODE_THUMB | un.UC_MODE_MCLASS)
        u.ctl_set_cpu_model(r.UC_CPU_ARM_CORTEX_M33)
        for base, size in [(0x0c080000,0x800000), (0x2c080000,0x800000),
                           (0x20000000,0x160000), (0xe000e000,0x2000), (0x07ffa000,0x4000)]:
            u.mem_map(base,size)
        u.mem_write(0x0c080000,fw);u.mem_write(0x2c080000,fw)
        psram = ctypes.create_string_buffer(0x2000000)
        for base in (0x1c000000,0x3c000000):
            u.mem_map_ptr(base,0x2000000,un.UC_PROT_ALL,ctypes.cast(psram,ctypes.c_void_p).value)
        def word(a,v=None):
            if v is not None:u.mem_write(a,struct.pack('<I',v))
            return struct.unpack('<I',u.mem_read(a,4))[0]
        for a,v in [(0xe000ed90,8<<8),(0xe000ed94,5),(0xe000edc0,0x00447722),
                    (0x07ffa000,1),(0x07ffc000,1),(profile['B11_MPU_BITMAP'],15),
                    (profile['B11_UMEM_SLOT'],profile['B11_UMEM_DESCRIPTOR']),
                    (profile['B11_KMEM_SLOT'],0x200f0b18)]:word(a,v)
        for heap,lo,hi in [(profile['B11_UMEM_DESCRIPTOR'],0x3cf7e1e0,0x3dfefff8),
                            (0x200f0b18,0x200f0c78,0x2015f250)]:
            word(heap+0x14,lo);word(heap+0x18,hi)
        # Exact boot copy, including the register tables overwritten by the old cave.
        original=fw[0x23b4:0xd040];u.mem_write(0x200765c0,original)
        mailbox,code,stop=0x3d000000,0x1d000020,0x1c000100
        stage1=bytearray((resources/f'canopus_stage1-{TARGET}.bin').read_bytes())
        struct.pack_into('<I',stage1,4,mailbox);u.mem_write(code,bytes(stage1));word(mailbox,0x7ffffffe)
        allocations,freed,fds,ctor_calls={},[],{},[]
        next_alloc=0x3d100000
        resident=[None]
        regs=[r.UC_ARM_REG_R0,r.UC_ARM_REG_R1,r.UC_ARM_REG_R2]
        def native(uc,pc,size,data):
            nonlocal next_alloc
            args=[uc.reg_read(reg) for reg in regs];result=0
            if pc == (profile['B11_MM_MALLINFO']&~1):
                # N67 returns six words, unlike the seven-word newer ABI.
                self.assertIn(args[1],(profile['B11_UMEM_DESCRIPTOR'],0x200f0b18))
                uc.mem_write(args[0],struct.pack('<6I',0xe00000,1,1,0xd00000,0x100000,0xd00000));result=args[0]
            elif pc == (profile['B11_MM_MEMALIGN']&~1):
                self.assertEqual(args[0],profile['B11_UMEM_DESCRIPTOR'])
                align,length=args[1:];next_alloc=(next_alloc+align-1)&~(align-1)
                result=next_alloc;allocations[result]=length;next_alloc+=length+32
                if length>len(files['/data/canopus/supervisor.elf']):
                    resident[0]=result
            elif pc == (profile['B11_UMEM_FREE']&~1):freed.append(args[0])
            elif pc == (profile['FW_NUTTX_OPEN']&~1):
                path=bytes(uc.mem_read(args[0],100)).split(b'\0')[0].decode()
                self.assertIn(path,files);result=len(fds)+3;fds[result]=[files[path],0]
            elif pc == (profile['FW_NUTTX_READ']&~1):
                content,at=fds[args[0]];chunk=content[at:at+args[2]]
                uc.mem_write(args[1],chunk);fds[args[0]][1]+=len(chunk);result=len(chunk)
            elif pc == (profile['FW_NUTTX_CLOSE']&~1):pass
            else:raise AssertionError(hex(pc))
            uc.reg_write(r.UC_ARM_REG_R0,result);uc.reg_write(r.UC_ARM_REG_PC,uc.reg_read(r.UC_ARM_REG_LR))
        for name in ['B11_MM_MALLINFO','B11_MM_MEMALIGN','B11_UMEM_FREE','FW_NUTTX_OPEN','FW_NUTTX_READ','FW_NUTTX_CLOSE']:
            pc=profile[name]&~1;u.hook_add(un.UC_HOOK_CODE,native,begin=pc,end=pc)
        def ctor(uc,pc,size,data):
            if resident[0] is None:return
            base=resident[0]-0x20000000
            for name in ['canopus_sup_ctor_mailbox','canopus_manager_target_init']:
                if pc==base+(symbols[name]&~1):
                    self.assertEqual(uc.reg_read(r.UC_ARM_REG_R0),mailbox)
                    ctor_calls.append(name)
                    if name=='canopus_sup_ctor_mailbox':word(mailbox,0)
                    uc.reg_write(r.UC_ARM_REG_PC,uc.reg_read(r.UC_ARM_REG_LR))
        u.hook_add(un.UC_HOOK_CODE,ctor,begin=0x1d000000,end=0x1dffffff)
        u.reg_write(r.UC_ARM_REG_SP,0x2015df00);u.reg_write(r.UC_ARM_REG_LR,stop|1)
        u.emu_start(code|1,stop,count=12000000)
        self.assertEqual(u.reg_read(r.UC_ARM_REG_PC),stop)
        self.assertEqual(word(mailbox),0)
        self.assertEqual(ctor_calls,['canopus_sup_ctor_mailbox','canopus_manager_target_init'])
        self.assertEqual(set(allocations)-set(freed),{resident[0]})
        self.assertEqual(bytes(u.mem_read(0x200765c0,len(original))),original)
        self.assertEqual(word(profile['B11_MPU_BITMAP']),15)
        self.assertEqual(word(0x07ffc034),1)
        self.assertEqual(word(0x07ffa038),1)

if __name__ == '__main__':unittest.main()
