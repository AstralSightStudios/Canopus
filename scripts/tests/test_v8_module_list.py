"""Exercise the compiled v8 native module-list renderer, with modeled LVGL geometry."""
import importlib.util
import json
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest

import test_native_registration as registration
from test_service_timer_pump import ROOT, SRAM, SRAM_SIZE, build_image

WRAPPER = '#include "' + str(ROOT / 'tests/host/test_o66_launcher.c') + '"\n' + r'''
#include "canopus_veneer.h"
static struct canopus_target_ui_backend list_backend;
static struct canopus_ui_snapshot_v1 list_snapshot;
void fixture_list_init(void *root, void *title) {
    list_backend.root = root;
    list_backend.page_title = title;
    list_backend.page_index = CANOPUS_TARGET_PAGE_MODULE_UI;
    list_snapshot.node_count = 7;
    canopus_memcpy(list_snapshot.strings, "List\0Action\0", 12);
    list_snapshot.nodes[0] = (struct canopus_ui_node_v1){.key=10,.type=CANOPUS_UI_NODE_NAVIGATION_PAGE,.primary_len=4};
    list_snapshot.nodes[1] = (struct canopus_ui_node_v1){.key=11,.type=CANOPUS_UI_NODE_NAVIGATION_HEADER,.primary_len=4,.flags=CANOPUS_UI_NODE_FLAG_VISIBLE};
    for (unsigned i=2; i<7; ++i)
        list_snapshot.nodes[i] = (struct canopus_ui_node_v1){.key=100+i,.type=CANOPUS_UI_NODE_ACTION_ROW,.primary_off=5,.primary_len=6,.event_id=i,.flags=CANOPUS_UI_NODE_FLAG_VISIBLE|CANOPUS_UI_NODE_FLAG_ENABLED};
}
int fixture_list_apply(uint32_t route) {
    list_snapshot.nodes[0].key=route;
    ++list_snapshot.generation;
    return target_ui_apply(&list_backend, &list_snapshot);
}
static uint32_t header_last_event, header_event_count;
static int32_t header_receive(void *cookie, const struct canopus_ui_event_v1 *event) {
    (void)cookie; header_last_event=event->event_id; ++header_event_count; return 0;
}
int fixture_header_init(void *root) {
    struct canopus_target_page_context *p=&manager_pages[manager_slot_for_page(CANOPUS_TARGET_PAGE_MODULE_UI)];
    p->backend.root=root; p->backend.page_index=CANOPUS_TARGET_PAGE_MODULE_UI;
    p->active=p->interactive=1;
    return canopus_ui_context_init(&p->native.ui,&target_ui_backend_api,&p->backend,header_receive,0);
}
int fixture_header_apply(unsigned back) {
    struct canopus_ui_context_v1 *ui=&manager_pages[manager_slot_for_page(CANOPUS_TARGET_PAGE_MODULE_UI)].native.ui;
    struct canopus_ui_tree_v1 *t; int rc=canopus_ui_tree_begin(ui,&t);
    struct canopus_ui_navigation_page_props_v1 p={sizeof(p),"Module",6};
    struct canopus_ui_navigation_header_props_v1 h={sizeof(h),"Header",6,"",0,701,back,0,0};
    if(!rc)rc=canopus_ui_navigation_page(t,1,&p);
    if(!rc)rc=canopus_ui_navigation_header(t,2,&h);
    if(!rc)rc=canopus_ui_end(t);
    if(!rc)rc=canopus_ui_end(t);
    return rc?rc:canopus_ui_tree_commit(t);
}
uint32_t fixture_header_last(void) {return header_last_event;}
uint32_t fixture_header_count(void) {return header_event_count;}
uint32_t fixture_header_title(void) {return (uint32_t)(uintptr_t)manager_pages[manager_slot_for_page(CANOPUS_TARGET_PAGE_MODULE_UI)].backend.page_title;}
int fixture_dialog(void) {
    const struct canopus_ui_node_v1 title={.key=900,.primary_len=4};
    const struct canopus_ui_node_v1 msg={.key=901,.primary_len=4};
    const struct canopus_ui_node_v1 cancel={.key=902,.primary_len=4,.event_id=50};
    const struct canopus_ui_node_v1 confirm={.key=903,.primary_len=4,.event_id=51};
    list_snapshot.nodes[7]=title;list_snapshot.nodes[8]=msg;
    list_snapshot.nodes[9]=cancel;list_snapshot.nodes[10]=confirm;
    const struct canopus_ui_node_v1 *buttons[]={&list_snapshot.nodes[9],&list_snapshot.nodes[10]};
    return target_dialog_show(&list_backend,&list_snapshot,&list_snapshot.nodes[7],&list_snapshot.nodes[8],buttons);
}
uint32_t fixture_overlay(void) { return (uint32_t)(uintptr_t)list_backend.dialog.overlay; }
void fixture_extra_row(void) {
    list_backend.rows[20]=((void *(*)(void *,void *))(uintptr_t)FW_LV_OBJECT_CREATE)(list_backend.root,0);
}
uint32_t fixture_list_pointer(unsigned i) {
    return (uint32_t)(uintptr_t)(i == 0 ? list_backend.content_root : list_backend.rows[i-1]);
}
uint32_t fixture_list_address(unsigned i) {
    const uint32_t addresses[]={FW_LV_OBJECT_CREATE,FW_LV_LABEL_CREATE,FW_LV_OBJECT_SET_SIZE,FW_LV_ALIGN_TO,
        FW_LV_OBJECT_ADD_FLAG,FW_LV_OBJECT_CLEAR_FLAG,FW_LV_OBJECT_SET_LOCAL_STYLE_PROP,FW_LV_LABEL_SET_TEXT,
        FW_LVX_FONT_CREATE,FW_LV_OBJECT_SET_TEXT_FONT,FW_LV_EVENT_ADD,FW_LV_PAGE_TITLE_SET_TEXT,
        FW_LV_OBJECT_SCROLL_TO_Y,
#ifdef FW_UI_OBJECT_GET_SCROLL_Y
        FW_UI_OBJECT_GET_SCROLL_Y
#else
        0
#endif
        ,FW_LV_PAGE_TITLE_CREATE
    };return addresses[i];
}
'''

class V8ModuleListTests(unittest.TestCase):
    call = registration.NativeRegistrationTests.call

    @classmethod
    def setUpClass(cls):
        try:
            import unicorn
            from unicorn import arm_const
        except ImportError as exc:
            raise unittest.SkipTest('Python unicorn is required') from exc
        cls.unicorn, cls.regs = unicorn, arm_const
        spec=importlib.util.spec_from_file_location('v8_list_elf', ROOT/'tests/hook/test_thumb.py')
        helper=importlib.util.module_from_spec(spec);spec.loader.exec_module(helper)
        cls.work=tempfile.TemporaryDirectory(prefix='canopus-v8-list-');cls.addClassCleanup(cls.work.cleanup)
        cls.images={}
        for target, flags, width, height, top in [
            ('xiaomi-band-9-pro-3.1.190',['-DCANOPUS_MGR_APPINFO_190','-DCANOPUS_MGR_HAS_MODULE_UI=1','-DCANOPUS_MGR_HAS_LAUNCHER_PUBLISH=1','-DCANOPUS_MGR_TITLE_USER_DATA','-DCANOPUS_MGR_TEXT_FONT_PROP=0x57'],336,480,66),
            ('xiaomi-band-10-3.1.33',['-DCANOPUS_MGR_APPINFO_1028'],212,520,68),
        ]:
            out=Path(cls.work.name)/target;out.mkdir()
            try:
                image=build_image(out,target,flags,shutil.which('clang'),shutil.which('ld.lld'),helper.load_elf,
                    wrapper_source=WRAPPER,exports=('fixture_dialog','fixture_overlay','fixture_extra_row','fixture_list_init','fixture_list_apply','fixture_list_pointer','fixture_list_address','fixture_header_init','fixture_header_apply','fixture_header_last','fixture_header_title','fixture_header_count'),
                    sources=(*registration.SOURCES,'sdk/c/canopus_aeabi_mem.c'))
            except subprocess.CalledProcessError as exc:
                raise RuntimeError(exc.stderr) from exc
            cls.images[target]=(image,width,height,top)

    def machine(self,target,actual_getter=False):
        image,width,height,top=self.images[target]
        blob,segments,self.symbols=image
        u=self.unicorn.Uc(self.unicorn.UC_ARCH_ARM,self.unicorn.UC_MODE_THUMB|self.unicorn.UC_MODE_MCLASS)
        u.mem_map(SRAM,SRAM_SIZE);u.mem_map(0x0c000000,0x1000000)
        for segment in segments:
            if segment[0]==1 and segment[4]:u.mem_write(segment[2],blob[segment[1]:segment[1]+segment[4]])
        self.objects={0x20300000:dict(x=0,y=0,w=width,h=height,scroll=0,parent=0),0x20300100:dict(x=0,y=0,w=width,h=top,scroll=0,parent=0x20300000)}
        addresses=[self.call(u,'fixture_list_address',i)&~1 for i in range(15)]
        self.scroll_calls=[]
        self.order=[]
        def move(uc,pc,size,data):
            obj=uc.reg_read(self.regs.UC_ARM_REG_R0)
            self.order.remove(obj);self.order.append(obj)
            uc.reg_write(self.regs.UC_ARM_REG_PC,uc.reg_read(self.regs.UC_ARM_REG_LR))
        move_addr=int(json.loads((ROOT/'targets'/target/'symbols'/(target+'.ui.lv_obj_move_to_index.json')).read_text())['callable_address'],16)&~1
        u.hook_add(self.unicorn.UC_HOOK_CODE,move,begin=move_addr,end=move_addr)
        self.titles={}
        def native(uc,pc,size,data):
            r=self.regs;args=[uc.reg_read(reg) for reg in (r.UC_ARM_REG_R0,r.UC_ARM_REG_R1,r.UC_ARM_REG_R2,r.UC_ARM_REG_R3)]
            a,b,c,d=args;result=0;which=addresses.index(pc)
            if which in (0,1):
                result=0x20300200+len(self.objects)*0x100
                self.objects[result]=dict(parent=a,x=0,y=0,w=0,h=0,scroll=0);self.order.append(result)
            elif which==2:self.objects[a].update(w=b,h=c)
            elif which==3:
                y=struct.unpack('<i',uc.mem_read(uc.reg_read(r.UC_ARM_REG_SP),4))[0]
                x=d if d<0x80000000 else d-0x100000000
                obj,base=self.objects[a],self.objects[b];parent=self.objects[obj['parent']]
                if c==2:obj.update(x=base['x']+(base['w']-obj['w'])//2+x,y=base['y']+y+parent['scroll'])
                elif c==14:obj.update(x=base['x']+(base['w']-obj['w'])//2+x,y=base['y']+base['h']+y)
            elif which==8:result=0x203e0000
            elif which==12:
                self.objects[a]['scroll']=b;self.scroll_calls.append(b)
            elif which==13:result=self.objects[a]['scroll']
            elif which==14:
                result=0x20300200+len(self.objects)*0x100
                self.objects[result]=dict(parent=a,x=0,y=0,w=width,h=top,scroll=0)
                label=result+0x40;icon=result+0x60 if c else 0
                uc.mem_write(result+36,struct.pack('<II',icon,label))
                user=struct.unpack('<I',uc.mem_read(uc.reg_read(r.UC_ARM_REG_SP),4))[0]
                self.titles[result]=dict(mode=c,callback=d,user=user,label=label,icon=icon)

            uc.reg_write(r.UC_ARM_REG_R0,result);uc.reg_write(r.UC_ARM_REG_PC,uc.reg_read(r.UC_ARM_REG_LR))
        for index,addr in enumerate(addresses):
            if addr and not (actual_getter and index == 13):u.hook_add(self.unicorn.UC_HOOK_CODE,native,begin=addr,end=addr)
        self.call(u,'fixture_list_init',0x20300000,0x20300100)
        return u,width,height,top

    def test_reused_dialog_stays_above_new_manager_rows(self):
        for target in self.images:
            with self.subTest(target=target):
                u,_,_,_=self.machine(target)
                self.assertEqual(self.call(u,'fixture_list_apply',10),0)
                self.assertEqual(self.call(u,'fixture_dialog'),0)
                overlay=self.call(u,'fixture_overlay')
                self.assertEqual(self.call(u,'fixture_list_apply',10),0)
                self.call(u,'fixture_extra_row')
                self.assertEqual(self.call(u,'fixture_dialog'),0)
                root_children=[p for p in self.order if self.objects[p]['parent']==0x20300000]
                self.assertEqual(root_children[-1],overlay,'reused modal must cover rows created after its first confirmation')

    def test_native_header_back_visibility_and_click_follow_semantic_header(self):
        u, _, _, _ = self.machine('xiaomi-band-9-pro-3.1.190')
        self.assertEqual(self.call(u,'fixture_header_init',0x20300000),0)
        self.assertEqual(self.call(u,'fixture_header_apply',0),0)
        root_title=self.call(u,'fixture_header_title')
        self.assertEqual(self.titles[root_title]['mode'],0)
        self.assertEqual(self.call(u,'fixture_header_apply',1),0)
        child_title=self.call(u,'fixture_header_title')
        title=self.titles[child_title]
        self.assertEqual(title['mode'],1,'visible semantic back must create a stock back title')
        self.assertTrue(title['callback'])
        event=0x203d0000
        u.mem_write(event,struct.pack('<4I',title['icon'],title['icon'],7,title['user']))
        self.symbols['title_callback']=title['callback']
        self.call(u,'title_callback',event)
        self.assertEqual(self.call(u,'fixture_header_last'),701)
        self.assertEqual(self.call(u,'fixture_header_apply',0),0)
        self.assertEqual(self.call(u,'fixture_header_title'),root_title)
        # A delayed event from the now hidden child title must not pop the root.
        self.call(u,'title_callback',event)
        self.assertEqual(self.call(u,'fixture_header_last'),701)
        self.assertEqual(self.call(u,'fixture_header_count'),1)
        self.assertEqual(self.call(u,'fixture_header_apply',1),0)
        self.assertEqual(self.call(u,'fixture_header_title'),child_title)
        self.assertEqual(len(self.titles),2,'back toggles reuse native titles without object growth')

    def test_exact_n67_scroll_getter_signed_abi(self):
        path = os.environ.get('CANOPUS_N67_FIRMWARE')
        if not path:
            self.skipTest('Exact n67 3.1.190 firmware is required')
        firmware = Path(path).read_bytes()
        self.assertEqual(hashlib.sha256(firmware).hexdigest(),
                         '3e264bc267431ec71843cc7c2e4acd928b9280ea39ee1cd888636adcebabf82f')
        u, _, _, _ = self.machine('xiaomi-band-9-pro-3.1.190', actual_getter=True)
        u.mem_write(0x0c080000, firmware)
        self.symbols['getter'] = self.call(u, 'fixture_list_address', 13)
        obj, attrs = 0x20300000, 0x20301000
        self.assertEqual(self.call(u, 'getter', obj), 0)
        u.mem_write(obj + 8, struct.pack('<I', attrs))
        for value in (0, 180, -7):
            u.mem_write(attrs + 18, struct.pack('<h', -value))
            self.assertEqual(self.call(u, 'getter', obj), value)

    def test_first_entry_uses_panel_geometry_before_placing_rows(self):
        for target in self.images:
            with self.subTest(target=target):
                u,width,height,top=self.machine(target)
                self.assertEqual(self.call(u,'fixture_list_apply',10),0)
                body=self.objects[self.call(u,'fixture_list_pointer',0)]
                self.assertEqual((body['x'],body['y'],body['w'],body['h']),(0,top,width,height-top))
                row=self.objects[self.call(u,'fixture_list_pointer',1)]
                self.assertEqual((row['x'],row['w']),(8,width-16))

    def test_action_refresh_does_not_add_scroll_to_row_origin_and_restores_routes(self):
        for target in self.images:
            with self.subTest(target=target):
                u,width,height,top=self.machine(target)
                self.assertEqual(self.call(u,'fixture_list_apply',10),0)
                body=self.objects[self.call(u,'fixture_list_pointer',0)];body['scroll']=180
                self.scroll_calls.clear()
                self.assertEqual(self.call(u,'fixture_list_apply',10),0)
                row=self.objects[self.call(u,'fixture_list_pointer',1)]
                self.assertEqual(row['y'],body['y'],'action refresh must keep logical row origin')
                self.assertEqual(body['scroll'],180)
                self.assertEqual(self.scroll_calls,[])
                self.assertEqual(self.call(u,'fixture_list_apply',20),0)
                self.assertEqual(body['scroll'],0)
                body['scroll']=80
                self.assertEqual(self.call(u,'fixture_list_apply',10),0)
                self.assertEqual(body['scroll'],180)

if __name__=='__main__':unittest.main()
