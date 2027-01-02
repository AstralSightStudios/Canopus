"""Execute real module-page descriptor/back glue for the reviewed targets.

The ARM target source and portable UI/model/client runtime are real; registry,
heap, rendering and firmware finish are modeled. This is host/emulator evidence.
"""
import importlib.util
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import unittest

from test_service_timer_pump import ROOT, SRAM, SRAM_SIZE, STACK, STOP, build_image

TARGETS = (
    "xiaomi-band-11-4.100.155",
    "xiaomi-band-11-4.100.179",
    "xiaomi-band-11-4.100.188",
    "xiaomi-band-11-4.100.211",
    "xiaomi-band-11-4.100.230",
    "xiaomi-band-10-pro-3.101.043",
    "redmi-watch-6-3.100.031",
)
ROUTE_TARGETS = (*TARGETS, "redmi-watch-6-3.100.043")
PAYLOAD = 0x203F1001  # Borrowed payload need not be uint16-aligned.
EXPORTS = (
    "test_prepare", "test_open", "test_callback", "test_other_descriptor",
    "test_destroy", "test_pause", "test_inactive",
    "test_title_back", "test_finish_address", "test_heap_address", "test_heap_size",
    "test_state", "test_finish_destroy",
    "test_route_prepare", "test_route_request", "test_route_poll", "test_route_goto",
    "test_route_pop", "test_route_posted_close", "test_route_memory",
    "test_manager_open", "test_manager_interactive", "test_manager_title_flags",
    "test_route_goto_mode", "test_route_complete_goto", "test_route_suspend_resume",
)


class ModulePageBackTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        try:
            import unicorn
            from unicorn import arm_const
        except ImportError as exc:
            raise unittest.SkipTest("Python unicorn is required") from exc
        cc = os.environ.get("CLANG") or shutil.which("clang")
        linker = os.environ.get("LD_LLD") or shutil.which("ld.lld")
        if not cc or not linker:
            raise unittest.SkipTest("ARM clang and ld.lld are required")
        cls.unicorn, cls.regs = unicorn, arm_const
        spec = importlib.util.spec_from_file_location(
            "module_back_thumb_elf", ROOT / "tests/hook/test_thumb.py")
        helper = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(helper)
        cls.temp = tempfile.TemporaryDirectory(prefix="canopus-module-page-back-")
        cls.addClassCleanup(cls.temp.cleanup)
        cls.images = {}
        fixture = ROOT / "tests/host/test_module_page_back.c"
        wrapper = '#include "' + str(fixture) + '"\n'
        baseline = os.environ.get("CANOPUS_MANAGER_BACK_SOURCE")
        if baseline:
            wrapper = '#define CANOPUS_MANAGER_TARGET_SOURCE "' + baseline + '"\n' + wrapper
        sources = ("runtime/ui/canopus_ui.c", "manager/ui/canopus_manager.c",
                   "runtime/i18n/canopus_catalog.c", "manager/ui/canopus_i18n.c",
                   "manager/ui/canopus_manager_native.c", "manager/client/canopus_client.c",
                   "manager/protocol/canopus_protocol.c", "runtime/module/canopus_module.c",
                   "runtime/lifecycle/canopus_lifecycle.c")
        for target in (*ROUTE_TARGETS, "xiaomi-band-10-pro-3.101.036"):
            out = Path(cls.temp.name) / target
            out.mkdir()
            try:
                source = wrapper + 'uint32_t test_manager_title_flags(uint32_t page) { return manager_title_flags(page); }\n'
                exports = EXPORTS
                if target == 'redmi-watch-6-3.100.043':
                    source = '#define CANOPUS_P65_LOW_RAM 1\n' + source
                    exports += ('test_lazy_manager',)
                cls.images[target] = build_image(
                    out, target, [], cc, linker, helper.load_elf,
                    wrapper_source=source, exports=exports, sources=sources)
            except subprocess.CalledProcessError as exc:
                raise RuntimeError(exc.stderr) from exc

    def call(self, u, name, *args):
        address = self.symbols[name] if isinstance(name, str) else name
        r = self.regs
        u.reg_write(r.UC_ARM_REG_XPSR, 0x01000000)
        u.reg_write(r.UC_ARM_REG_SP, STACK)
        u.reg_write(r.UC_ARM_REG_LR, STOP | 1)
        for reg, value in zip((r.UC_ARM_REG_R0, r.UC_ARM_REG_R1,
                               r.UC_ARM_REG_R2, r.UC_ARM_REG_R3), (*args, 0, 0, 0, 0)):
            u.reg_write(reg, value)
        u.emu_start(address | 1, STOP, count=1000000)
        self.assertEqual(u.reg_read(r.UC_ARM_REG_PC), STOP, "Thumb call did not return")
        self.assertEqual(self.freed_reads, [], "Page storage read after synchronous destruction")
        value = u.reg_read(r.UC_ARM_REG_R0)
        return value if value < 0x80000000 else value - 0x100000000

    def machine(self, target, launcher=0, mode=0, opened=True, synchronous=True):
        blob, segments, self.symbols = self.images[target]
        u = self.unicorn.Uc(self.unicorn.UC_ARCH_ARM,
                            self.unicorn.UC_MODE_THUMB | self.unicorn.UC_MODE_MCLASS)
        u.mem_map(SRAM, SRAM_SIZE)
        for segment in segments:
            if segment[0] == 1 and segment[4]:
                u.mem_write(segment[2], blob[segment[1]:segment[1] + segment[4]])
        self.freed_reads, self.finishes = [], []
        self.descriptor = self.call(u, "test_prepare", launcher, mode)
        self.callback = self.call(u, "test_callback", 0)
        self.phase = 0x4a if target.endswith(".043") else 0x48
        native = self.call(u, "test_finish_address")
        u.mem_map(native & ~0xFFF, 0x1000)
        expected_arg = self.descriptor if target in ("xiaomi-band-10-pro-3.101.043", "redmi-watch-6-3.100.031") else (
            (0xcc << 16) if launcher else (0xca << 16) | 3)

        def finish(uc, address, size, data):
            self.finishes.append(uc.reg_read(self.regs.UC_ARM_REG_R0))
            self.assertEqual(self.finishes[-1], expected_arg)
            if synchronous:
                uc.reg_write(self.regs.UC_ARM_REG_PC, self.symbols["test_finish_destroy"] | 1)
            else:
                uc.reg_write(self.regs.UC_ARM_REG_R0, 0)
                uc.reg_write(self.regs.UC_ARM_REG_PC, uc.reg_read(self.regs.UC_ARM_REG_LR))

        u.hook_add(self.unicorn.UC_HOOK_CODE, finish, begin=native & ~1, end=native & ~1)
        heap = self.call(u, "test_heap_address")
        heap_size = self.call(u, "test_heap_size")

        def read_heap(uc, access, address, size, value, data):
            released = struct.unpack("<I", uc.mem_read(self.symbols["fixture_released"], 4))[0]
            if released:
                self.freed_reads.append(address)

        u.hook_add(self.unicorn.UC_HOOK_MEM_READ, read_heap, begin=heap, end=heap + heap_size - 1)
        if opened:
            self.assertEqual(self.call(u, "test_open"), 0)
        return u

    def test_p65_lazy_manager(self):
        u = self.machine('redmi-watch-6-3.100.043', opened=False)
        self.assertGreater(self.call(u, 'test_lazy_manager'), 12000)

    def test_manager_title_buttons(self):
        # Overview, Modules, Detail (including confirmation), Device Info.
        # Module UI (3) has its own navigation header, not manager_page_on_create.
        for target in ROUTE_TARGETS:
            with self.subTest(target=target):
                u = self.machine(target, opened=False)
                flags = [self.call(u, 'test_manager_title_flags', page) for page in (0, 1, 2, 4)]
                self.assertEqual(flags, [1, 1, 1, 1] if target == 'redmi-watch-6-3.100.043'
                                 else [1, 0, 0, 0])

    def route_machine(self, target, resume_first=0):
        blob, segments, self.symbols = self.images[target]
        u = self.unicorn.Uc(self.unicorn.UC_ARCH_ARM,
                            self.unicorn.UC_MODE_THUMB | self.unicorn.UC_MODE_MCLASS)
        u.mem_map(SRAM, SRAM_SIZE)
        for segment in segments:
            if segment[0] == 1 and segment[4]:
                u.mem_write(segment[2], blob[segment[1]:segment[1] + segment[4]])
        self.freed_reads = []
        goto = self.call(u, "test_route_prepare", resume_first)
        finish = self.call(u, "test_finish_address")
        for base in {goto & ~0xfff, finish & ~0xfff}:
            u.mem_map(base, 0x1000)
        def navigate(uc, address, size, data):
            uc.reg_write(self.regs.UC_ARM_REG_PC, self.symbols["test_route_goto"] | 1)
        def pop(uc, address, size, data):
            if target == "redmi-watch-6-3.100.031":
                page = uc.reg_read(self.regs.UC_ARM_REG_R0)
                page_id, app_id = struct.unpack("<HH", uc.mem_read(page + 20, 4))
                self.assertEqual(app_id, 0xcc)
                self.assertLess(page_id, 16)
            uc.reg_write(self.regs.UC_ARM_REG_PC, self.symbols["test_route_pop"] | 1)
        u.hook_add(self.unicorn.UC_HOOK_CODE, navigate, begin=goto & ~1, end=goto & ~1)
        u.hook_add(self.unicorn.UC_HOOK_CODE, pop, begin=finish & ~1, end=finish & ~1)
        for kind, mask in ((0, "fixture_ui_freed"), (2, "fixture_records_freed")):
            base = self.call(u, "test_route_memory", kind)
            stride = self.call(u, "test_route_memory", kind + 1)
            def check_read(uc, access, address, size, value, data, base=base, stride=stride, mask=mask):
                freed = struct.unpack("<I", uc.mem_read(self.symbols[mask], 4))[0]
                if freed & (1 << ((address - base) // stride)):
                    self.freed_reads.append(address)
            u.hook_add(self.unicorn.UC_HOOK_MEM_READ, check_read, begin=base, end=base + 16 * stride - 1)
        self.assertEqual(self.call(u, "test_open"), 0)
        return u

    def test_manager_opens_registered_module_root_and_keeps_failed_source_live(self):
        for target in TARGETS:
            for failure in (0,1):
                with self.subTest(target=target,failure=failure):
                    blob,segments,self.symbols=self.images[target]
                    u=self.unicorn.Uc(self.unicorn.UC_ARCH_ARM,self.unicorn.UC_MODE_THUMB|self.unicorn.UC_MODE_MCLASS)
                    u.mem_map(SRAM,SRAM_SIZE)
                    for seg in segments:
                        if seg[0]==1 and seg[4]:u.mem_write(seg[2],blob[seg[1]:seg[1]+seg[4]])
                    self.freed_reads=[]
                    goto=self.call(u,"test_route_prepare",0)&~1
                    u.mem_map(goto&~0xfff,0x1000)
                    seen=[]
                    def navigate(uc,addr,size,data):
                        seen.append(uc.reg_read(self.regs.UC_ARM_REG_R0))
                        uc.reg_write(self.regs.UC_ARM_REG_R0,0xffffffff if failure else 0)
                        uc.reg_write(self.regs.UC_ARM_REG_PC,uc.reg_read(self.regs.UC_ARM_REG_LR))
                    u.hook_add(self.unicorn.UC_HOOK_CODE,navigate,begin=goto,end=goto)
                    result=self.call(u,"test_manager_open",failure)
                    self.assertEqual(seen,[0xcc0000])
                    self.assertEqual(result<0,bool(failure))
                    self.assertEqual(self.call(u,"test_manager_interactive"),failure)

    def test_deferred_routes_bind_subpages_and_restore_root_without_reopening(self):
        for target in ROUTE_TARGETS:
            for resume_first in (0, 1):
                with self.subTest(target=target, resume_first=resume_first):
                    u = self.route_machine(target, resume_first)
                    for route in (1, 2, 5, 2, 1, 0, 3, 4, 3, 0):
                        previous = self.state(u, 8)
                        self.assertEqual(self.call(u, "test_route_request", route), 0)
                        self.assertEqual(self.state(u, 8), previous)
                        self.assertEqual(self.state(u, 12), 1)
                        self.call(u, "test_route_poll")
                        self.assertEqual(self.state(u, 8), 100 + route)
                        self.assertEqual(self.state(u, 1), 0)  # child pop never closes app
                        self.assertEqual(self.state(u, 4), 0)
                    self.assertEqual(self.state(u, 9), 1)
                    self.assertEqual(self.state(u, 10), 10)
                    self.assertEqual(self.state(u, 11), 10)  # every revoked context pauses

    def test_10pro_desktop_push_uses_firmware_lifecycle_offsets(self):
        for target in ("xiaomi-band-10-pro-3.101.036", "xiaomi-band-10-pro-3.101.043"):
            with self.subTest(target=target):
                u = self.route_machine(target)
                descriptor = struct.unpack("<I", u.mem_read(self.symbols["fixture_descriptor"], 4))[0]
                # Firmware dispatches +0x58 after create, then +0x50 on foreground.
                for offset in (88, 80):
                    callback = struct.unpack("<I", u.mem_read(descriptor + offset, 4))[0]
                    if callback:
                        self.assertEqual(self.call(u, callback, descriptor), 0)
                self.assertEqual(self.state(u, 10), 0)
                self.assertEqual(self.state(u, 11), 0)
                self.call(u, "test_route_goto_mode", 3)
                for previous, route in ((0, 1), (1, 2), (2, 5), (5, 1), (1, 0)):
                    self.assertEqual(self.call(u, "test_route_request", route), 0)
                    self.call(u, "test_route_poll")
                    if previous == 5:
                        self.assertEqual(self.state(u, 12), 1)  # skipped detail waits a heartbeat
                        self.call(u, "test_route_poll")
                    self.assertEqual(self.state(u, 1), 0, "Firmware pause must not close the app")
                    self.assertEqual(self.state(u, 8), 100 + route)
                    self.assertEqual(self.state(u, 6), 1)
                    self.assertEqual(self.state(u, 4), 0)
                self.assertEqual(self.state(u, 9), 1)
                self.assertEqual(self.state(u, 10), 5)
                self.assertEqual(self.state(u, 11), 5)
                destroy = struct.unpack("<I", u.mem_read(descriptor + 100, 4))[0]
                self.assertNotEqual(destroy, 0)
                self.call(u, destroy, descriptor)
                self.assertEqual(self.state(u, 1), 1)
                self.assertEqual(self.state(u, 5), 0)

    def test_delete_return_skips_the_removed_packages_detail_page(self):
        for target in ROUTE_TARGETS:
            for resume_first in (0, 1):
                with self.subTest(target=target, resume_first=resume_first):
                    u = self.route_machine(target, resume_first)
                    for previous, route in ((0, 1), (1, 2), (2, 5), (5, 1), (1, 0)):
                        self.assertEqual(self.call(u, "test_route_request", route), 0)
                        self.call(u, "test_route_poll")
                        if previous == 5:
                            # The resumed detail page is finished on the next
                            # heartbeat, never inside its own firmware resume.
                            self.assertEqual(self.state(u, 12), 1)
                            self.assertEqual(self.state(u, 6), 0)
                            self.assertEqual(self.call(u, "test_route_request", 0), -16)
                            self.call(u, "test_route_poll")
                        self.assertEqual(self.state(u, 12), 0)
                        self.assertEqual(self.state(u, 8), 100 + route)
                        self.assertEqual(self.state(u, 4), 0)  # no nested firmware finish
                    self.assertEqual(self.state(u, 9), 1)
                    self.assertEqual(self.state(u, 10), 5)  # no intermediate detail resume
                    self.assertEqual(self.state(u, 1), 0)
                    self.assertEqual(self.state(u, 4), 0)

    def test_accepted_async_goto_stays_pending_and_rejected_goto_restores_source(self):
        for target in ROUTE_TARGETS:
            with self.subTest(target=target):
                u = self.route_machine(target)
                self.call(u, "test_route_goto_mode", 1)
                self.assertEqual(self.call(u, "test_route_request", 1), 0)
                self.call(u, "test_route_poll")
                self.assertEqual(self.state(u, 8), 100)
                self.assertEqual(self.state(u, 10), 0)  # accepted != rejected
                self.assertEqual(self.state(u, 6), 0)
                self.assertEqual(self.call(u, "test_route_request", 1), -16)
                self.assertEqual(self.call(u, "test_route_complete_goto"), 0)
                self.assertEqual(self.state(u, 8), 101)
                self.assertEqual(self.state(u, 10), 1)
                self.call(u, "test_route_goto_mode", 2)
                self.assertEqual(self.call(u, "test_route_request", 2), 0)
                self.call(u, "test_route_poll")
                self.assertEqual(self.state(u, 8), 101)
                self.assertEqual(self.state(u, 6), 1)
                self.assertEqual(self.state(u, 10), 2)
                self.assertEqual(self.state(u, 4), 0)

    def test_external_pause_cancels_a_queued_move_without_leaving_route_busy(self):
        for target in ROUTE_TARGETS:
            with self.subTest(target=target):
                u = self.route_machine(target)
                self.assertEqual(self.call(u, "test_route_request", 1), 0)
                self.call(u, "test_route_suspend_resume")
                self.assertEqual(self.state(u, 12), 0)
                self.assertEqual(self.state(u, 8), 100)
                self.assertEqual(self.call(u, "test_route_request", 3), 0)
                self.call(u, "test_route_poll")
                self.assertEqual(self.state(u, 8), 103)
                self.assertEqual(self.state(u, 4), 0)

    def test_close_during_posted_commit_waits_for_outer_commit_and_closes_once(self):
        for target in ROUTE_TARGETS:
            for resume_first in (0, 1):
                with self.subTest(target=target, resume_first=resume_first):
                    u = self.route_machine(target, resume_first)
                    for route in (1, 2):
                        self.assertEqual(self.call(u, "test_route_request", route), 0)
                        self.call(u, "test_route_poll")
                    released = self.state(u, 2)
                    self.assertEqual(self.call(u, "test_route_posted_close"), 0)
                    self.assertEqual(self.state(u, 2), released)
                    self.assertEqual(self.state(u, 12), 1)
                    self.assertEqual(self.state(u, 4), 0)
                    # One finish per heartbeat: detail, resources, then root.
                    for remaining in (2, 1, 0):
                        self.call(u, "test_route_poll")
                        self.assertEqual(self.state(u, 12), int(remaining != 0))
                        self.assertEqual(self.state(u, 1), int(remaining == 0))
                        self.assertEqual(self.state(u, 13), int(remaining == 0))  # release after root close
                        self.assertEqual(self.state(u, 4), 0)
                    self.assertEqual(self.state(u, 5), 0)

    def state(self, u, index):
        return self.call(u, "test_state", index)

    def swipe(self, u, phase=None, descriptor=None, payload=PAYLOAD):
        self.assertNotEqual(self.callback, 0, "Module descriptor +104 is unset")
        if payload:
            u.mem_write(payload, b"\0" * 8 + struct.pack("<H", self.phase if phase is None else phase))
        return self.call(u, self.callback,
                         self.descriptor if descriptor is None else descriptor, payload)

    def test_descriptor_wiring_and_manager_pages_unchanged(self):
        for target in TARGETS:
            for launcher in (0, 1):
                with self.subTest(target=target, launcher=launcher):
                    u = self.machine(target, launcher, opened=False)
                    self.assertNotEqual(self.callback, 0)
                    self.assertEqual(struct.unpack("<I", u.mem_read(self.descriptor + 104, 4))[0],
                                     self.callback)
                    self.assertEqual(self.call(u, "test_callback", 1), self.callback)
                    self.assertEqual(self.call(u, "test_callback", 5), self.callback)
                    for page in range(3):
                        self.assertEqual(self.call(u, "test_callback", page + 2), 0)

    def test_completed_swipe_pops_internal_route_like_title(self):
        for target in TARGETS:
            for launcher in (0, 1):
                for title in (False, True):
                    with self.subTest(target=target, launcher=launcher, title=title):
                        u = self.machine(target, launcher)
                        if title:
                            self.call(u, "test_title_back")
                        else:
                            self.assertEqual(self.swipe(u), 1)
                        self.assertEqual(self.state(u, 0), 1)
                        self.assertEqual(self.state(u, 3), 2)
                        self.assertEqual(self.state(u, 8), 200)
                        self.assertEqual(self.state(u, 7), 0)  # unfinished transaction aborted
                        self.assertEqual(self.state(u, 6), 1)
                        self.assertEqual(self.state(u, 1), 0)
                        self.assertEqual(self.finishes, [])
                        self.assertEqual(self.state(u, 4), 0)

    def test_declined_back_lets_the_firmware_play_its_own_transition(self):
        # descriptor +104 must answer zero so sub_C69BB50 runs its own
        # finish_page and page-out animation; finishing the page here would
        # consume the gesture and skip it.
        for target in TARGETS:
            for launcher in (0, 1):
                for mode in (1, 4):
                    with self.subTest(target=target, launcher=launcher, mode=mode):
                        u = self.machine(target, launcher, mode)
                        self.assertEqual(self.swipe(u), 0)
                        self.assertEqual(self.state(u, 0), int(mode == 1))
                        self.assertEqual(self.finishes, [])
                        self.assertEqual(self.state(u, 1), 0)
                        self.assertEqual(self.state(u, 5), 1)
                        self.assertEqual(self.swipe(u), 0)  # still declined
                        self.assertEqual(self.finishes, [])
                        self.assertEqual(self.state(u, 4), 0)

    def test_title_back_still_finishes_a_declined_module(self):
        # A title tap has no firmware default behind it, so the host finishes.
        for target in TARGETS:
            for launcher in (0, 1):
                for mode in (1, 4):
                    with self.subTest(target=target, launcher=launcher, mode=mode):
                        u = self.machine(target, launcher, mode)
                        self.call(u, "test_title_back")
                        self.assertEqual(len(self.finishes), 1)
                        self.assertEqual(self.state(u, 0), int(mode == 1))
                        self.assertEqual(self.state(u, 1), 1)
                        self.assertEqual(self.state(u, 5), 0)
                        self.assertEqual(self.state(u, 4), 0)

    def test_self_close_is_consumed_with_no_second_finish(self):
        for target in TARGETS:
            for launcher in (0, 1):
                for mode in (2, 3):
                    for synchronous in (False, True):
                        with self.subTest(target=target, launcher=launcher,
                                          mode=mode, synchronous=synchronous):
                            u = self.machine(target, launcher, mode, synchronous=synchronous)
                            self.assertEqual(self.swipe(u), 1)
                            self.assertEqual(len(self.finishes), 1)
                            self.assertEqual(self.state(u, 0), 1)
                            if not synchronous:
                                self.assertEqual(self.state(u, 6), 0)
                                self.assertEqual(self.state(u, 1), 0)
                                self.call(u, "test_destroy")
                            self.assertEqual(self.state(u, 1), 1)
                            # The UI context, plus the page record that a launcher
                            # entry owns (the Manager module page uses the
                            # target's scratch record instead of the heap).
                            self.assertEqual(self.state(u, 2), 2 if launcher else 1)
                            self.assertEqual(self.state(u, 5), 0)
                            self.assertEqual(self.state(u, 4), 0)

    def test_noncompleted_phase_does_not_navigate(self):
        for target in TARGETS:
            for launcher in (0, 1):
                with self.subTest(target=target, launcher=launcher):
                    u = self.machine(target, launcher)
                    for phase in (0, self.phase - 1, self.phase + 0x100,
                                  0x48 if self.phase == 0x4a else 0x4a):
                        self.assertEqual(self.swipe(u, phase), 0)
                    self.assertEqual(self.state(u, 0), 0)
                    self.assertEqual(self.state(u, 6), 1)
                    self.assertEqual(self.finishes, [])

    def test_foreign_inactive_paused_and_stale_pages_are_ignored(self):
        for target in TARGETS:
            for launcher in (0, 1):
                for kind in ("foreign", "null-descriptor", "null-payload", "inactive", "paused", "unopened", "destroyed"):
                    with self.subTest(target=target, launcher=launcher, kind=kind):
                        u = self.machine(target, launcher, opened=kind != "unopened")
                        descriptor, payload = None, PAYLOAD
                        if kind == "foreign":
                            descriptor = self.call(u, "test_other_descriptor")
                        elif kind == "null-descriptor":
                            descriptor = 0
                        elif kind == "null-payload":
                            payload = 0
                        elif kind == "inactive":
                            self.call(u, "test_inactive")
                        elif kind == "paused":
                            self.call(u, "test_pause")
                        elif kind == "destroyed":
                            self.call(u, "test_destroy")
                        self.assertEqual(self.swipe(u, descriptor=descriptor, payload=payload), 0)
                        self.assertEqual(self.state(u, 0), 0)
                        self.assertEqual(self.finishes, [])
                        self.assertEqual(self.state(u, 4), 0)


if __name__ == "__main__":
    unittest.main()
