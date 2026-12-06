"""Execute exact firmware sibling reordering; model only repaint/notification sinks."""
import hashlib,json,os,struct,unittest
from pathlib import Path
ROOT=Path(__file__).resolve().parents[2]
class ModalFirmwareTests(unittest.TestCase):
 def test_reordering_preserves_all_siblings(self):
  try:
   import unicorn
   from unicorn import arm_const as R
  except ImportError:self.skipTest('Python unicorn is required')
  profiles=[('xiaomi-band-9-pro-3.1.190','CANOPUS_N67_FIRMWARE',0xc080000,4,0xc240ad4,0xc23b38a),
   ('xiaomi-band-10-3.1.28','CANOPUS_O66_3128_FIRMWARE',0xc0a0000,0x2c,0xc2b7bec,0xc2bb65a),
   ('xiaomi-band-10-3.1.33','CANOPUS_O66_3133_FIRMWARE',0xc0a0000,0x2c,0xc268910,0xc26bf98)]
  tested=0
  for target,env,base,count_offset,notify,invalidate in profiles:
   if not os.environ.get(env):continue
   with self.subTest(target=target):
    symbol=json.loads((ROOT/'targets'/target/'symbols'/(target+'.ui.lv_obj_move_to_index.json')).read_text())
    data=Path(os.environ[env]).read_bytes()
    self.assertEqual(hashlib.sha256(data).hexdigest(),symbol['provenance']['firmware_sha256'])
    u=unicorn.Uc(unicorn.UC_ARCH_ARM,unicorn.UC_MODE_THUMB|unicorn.UC_MODE_MCLASS)
    u.mem_map(0xc000000,0x1000000);u.mem_write(base,data);u.mem_map(0x20000000,0x400000)
    parent,attr,children,stop=0x20300000,0x20300100,0x20301000,0x203ff000
    objects=[0x20302000+i*0x100 for i in range(4)]
    u.mem_write(parent+8,struct.pack('<I',attr));u.mem_write(attr,struct.pack('<I',children))
    u.mem_write(attr+count_offset,struct.pack('<I',len(objects)))
    u.mem_write(children,struct.pack('<4I',*objects))
    for obj in objects:u.mem_write(obj+4,struct.pack('<I',parent))
    calls=[]
    def sink(uc,pc,size,unused):
     calls.append(pc);uc.reg_write(R.UC_ARM_REG_PC,uc.reg_read(R.UC_ARM_REG_LR))
    for address in (notify,invalidate):u.hook_add(unicorn.UC_HOOK_CODE,sink,begin=address,end=address)
    def move(obj,index):
     u.reg_write(R.UC_ARM_REG_SP,0x203f0000);u.reg_write(R.UC_ARM_REG_LR,stop|1)
     u.reg_write(R.UC_ARM_REG_R0,obj);u.reg_write(R.UC_ARM_REG_R1,index&0xffffffff)
     u.emu_start(int(symbol['callable_address'],16),stop,count=20000)
     self.assertEqual(u.reg_read(R.UC_ARM_REG_PC),stop)
     return list(struct.unpack('<4I',u.mem_read(children,16)))
    self.assertEqual(move(objects[0],-1),objects[1:]+objects[:1])
    self.assertEqual(move(objects[0],0),objects)
    self.assertEqual(move(objects[1],2),[objects[0],objects[2],objects[1],objects[3]])
    self.assertEqual(move(objects[1],99),[objects[0],objects[2],objects[1],objects[3]])
    self.assertEqual(calls,[notify,invalidate]*3)
    tested+=1
  if not tested:self.skipTest('Exact firmware paths are required via CANOPUS_N67/O66_3128/O66_3133_FIRMWARE')
if __name__=='__main__':unittest.main(verbosity=2)
