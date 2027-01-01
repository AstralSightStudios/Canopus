#!/usr/bin/env python3
"""RW6 P65 smoke using a full OTA, a fresh Mirage library and the real UI.

Set CANOPUS_RW6_VERSION=043 for .043 (default 031).
Set CANOPUS_RW6_031_OTA / CANOPUS_RW6_043_OTA or pass --ota. Requires miragectl
and the AstroBox smoke bridge. Facetory with Lua layouts is required on .031;
.043 can instead use the bundled packager (Pillow, DejaVu Sans Bold, luac). Apply mirage-canopus-receipts.patch
in the test copy of AstroBoxBridge to retain CPC2 command results. For builds
that take the first SDP result, apply astrobox-rw6-spp.patch to its AstroBox dependency.
Every cold boot explicitly runs the installer face. No startup script is edited.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import time
import tomllib

from band11_smoke import validate_report, verify_ap
from emu_config import BRIDGE, CANOPUS, MIRAGECTL, PACKAGER, ROOT
from ui_pages import Band11, GALLERY_TITLE_BACK, ctl, pixel, png_rows, preview_png

VERSION = os.getenv("CANOPUS_RW6_VERSION", "031")
if VERSION not in ("031", "043"):
    raise ValueError("CANOPUS_RW6_VERSION must be 031 or 043")
TARGET = f"redmi-watch-6-3.100.{VERSION}"
PACK = ROOT / "targets" / TARGET
CONFIG = tomllib.loads((PACK / "target.toml").read_text())
IDENTITY = json.loads((PACK / "evidence/firmware-identity.json").read_text())
ARCHIVE = IDENTITY["archive"]
FIRMWARE = Path(ARCHIVE["name"]).stem
FACE_ID = VERSION.zfill(12)
EXPECTED_PROBE = Band11.expected_probe + ["open 0/3/1", "detail 1/3/1", "pop 0/3/1", "close 0/3/1"]
EXPECTED_SKIPS = {"QuickApp Features: no QuickApp dispatch on this target"}


def require(ok, message):
    if not ok:
        raise RuntimeError(message)


def fingerprint(path):
    with path.open("rb") as stream:
        return {"bytes": path.stat().st_size, "sha256": hashlib.file_digest(stream, "sha256").hexdigest()}


def check_file(path, expected):
    actual = fingerprint(path)
    require(actual["bytes"] == expected["bytes"] and actual["sha256"] == expected["sha256"],
            f"Size or SHA-256 mismatch for {path.name}")


def build(work, packages):
    subprocess.run(["sh", "scripts/build_canopus_supervisor.sh"], cwd=ROOT, check=True,
                   env=dict(os.environ, CANOPUS_TARGET=TARGET))
    face = work / "face"
    face.mkdir()
    source = ROOT / "watchfaces/canopus-installer-prod/redmi-watch"
    subprocess.run([sys.executable, ROOT / "scripts/build_redmi_watch_installer.py",
                    "--native-only", "--output-dir", face], check=True)
    for item in ("manager_icon.bin", "canopus_i18n.bin", "status_idle.bin",
                 "status_ok.bin", "status_warn.bin", "status_err.bin",
                 *(f"canopus_{part}-{TARGET}.bin" for part in ("insmod", "supervisor"))):
        shutil.copyfile(source / item, face / item)
    preview_png(face / "preview.png", (432, 514))
    if VERSION == '043' and not PACKAGER.is_file():
        subprocess.run([sys.executable, ROOT / 'scripts/package_rw6_manager.py',
                        work / 'installer.bin'], check=True)
    else:
        subprocess.run([PACKAGER, face, "--name", "Canopus", "--package-id", FACE_ID, "--width", "432",
                        "--height", "514", "-o", work / "installer.bin"], check=True)
    for name in packages:
        package = work / f"{name}.canopus"
        manifest = ROOT / f"modules/examples/{name}/Canopus.toml"
        subprocess.run([CANOPUS, "package", "--build", "--manifest", manifest, "--output", package],
                       cwd=ROOT, check=True)
        subprocess.run([CANOPUS, "package", "verify", package], cwd=ROOT, check=True)


def request(method, **params):
    return method + "=" + json.dumps(params)


def results(output, count):
    # The first two calls are status and connect. Never echo raw bridge output.
    replies = {}
    for line in output.splitlines():
        if '"type":"result"' in line:
            message = json.loads(line[line.index("{"):])
            if message["type"] == "result":
                require(message["ok"], f"AstroBox call {message['id']} failed")
                replies[message["id"]] = message.get("result")
    require(all(i in replies for i in range(1, count + 3)), "Incomplete AstroBox replies")
    require(replies[2]["firmwareVersion"] == CONFIG["firmware_version"], "Wrong firmware on companion link")
    return [replies[i] for i in range(3, count + 3)]


class Watch:
    def __init__(self, work, shots):
        self.work = work
        self.shots = shots
        self.library = work / "Library"
        self.device = "rw6-" + work.name.split("-")[-1]
        self.boots = 0
        self.running = False
        self.capture = {"schema": 1, "target_id": TARGET, "ota_sha256": ARCHIVE["sha256"],
                        "startup": "manual_installer_face", "boots": []}

    def create(self, ota):
        self.library.mkdir()
        os.environ["MIRAGE_LIBRARY"] = str(self.library)
        require(Path(ctl("library").strip()).resolve() == self.library.resolve(),
                "Mirage ignored the isolated library")
        ctl("firmware", "import", ota)
        self.firmware = self.library / "Firmwares" / FIRMWARE
        for name, spec in IDENTITY["partitions"].items():
            check_file(self.firmware / name, spec)
        self.capture["partitions"] = IDENTITY["partitions"]
        artifacts = [self.work / "installer.bin", *sorted(self.work.glob("*.canopus")),
                     *sorted((self.work / "face").glob(f"*-{TARGET}.bin"))]
        self.capture["artifacts"] = {path.name: fingerprint(path) for path in artifacts}
        ctl("create", self.device, "--firmware", FIRMWARE, "--no-shell")
        self.directory, = (self.library / "Devices").glob("*/device.json")
        self.directory = self.directory.parent
        print("Full OTA and five imported partitions verified")

    def boot(self):
        ctl("boot", self.device, "--no-shell")
        self.running = True
        self.boots += 1
        self.runtime = json.loads((self.directory / "runtime.json").read_text())
        args = shlex.split(self.runtime["commandLine"])
        ap = Path(args[args.index("-kernel") + 1])
        require(ap.samefile(self.firmware / "vela_ap.bin"), "Wrong QEMU kernel")
        verify_ap(ap, CONFIG["firmware_sha256"])
        self.current = {"kernel_sha256": CONFIG["firmware_sha256"], "cpc2": []}
        self.capture["boots"].append(self.current)
        print(f"Boot {self.boots}: verified QEMU -kernel, waiting for the stock UI")
        time.sleep(48)
        self.wake()

    def stop_and_verify_image(self):
        ctl("shutdown", self.device)
        self.running = False
        log = (self.directory / "Logs/console.log").read_bytes()
        require(log.count(b"system power on") == 1, f"Unexpected boot count on boot {self.boots}")
        elf = self.read("supervisor.elf")
        require(elf == (self.work / f"face/canopus_supervisor-{TARGET}.bin").read_bytes(),
                "Installed Supervisor differs from the verified ELF")
        self.current.update(power_on_count=log.count(b"system power on"),
                            elf_sha256=hashlib.sha256(elf).hexdigest())

    def shutdown(self):
        self.stop_and_verify_image()
        primary = self.read("registry.bin")
        require(len(primary) == 784 and primary[:4] == b"CDR1" and primary == self.read("registry.bak"),
                "Invalid or inconsistent registry copies")
        listing = ctl("fs", "ls", self.device, "nand_data", "/canopus")
        require("registry.tmp" not in listing, "Uncommitted registry")
        self.current.update(registry_bytes=len(primary), registry_sha256=hashlib.sha256(primary).hexdigest(),
                            backup_identical=True, registry_tmp=False)
        print(f"Boot {self.boots}: one power-on, verified ELF and registry copies")

    def read(self, name):
        dest = self.work / "readback"
        dest.unlink(missing_ok=True)
        ctl("fs", "get", self.device, "nand_data", "/canopus/" + name, dest)
        return dest.read_bytes()

    def shot(self, name):
        path = self.shots / f"{self.boots}-{name}.png"
        ctl("screenshot", self.device, path)
        rows, bpp = png_rows(path)
        require(len(rows) == 514 and len(rows[0]) == 432 * bpp, "Unexpected screen size")
        require(any(max(row[::bpp]) > 100 for row in rows), f"Blank screen: {path}")
        return lambda x, y: tuple(rows[y][x * bpp:x * bpp + 3])

    def wake(self):
        path = self.work / "screen.png"
        ctl("screenshot", self.device, path)
        if path.stat().st_size < 4000:
            ctl("button", self.device, "home")
            time.sleep(1)

    def tap(self, x, y, delay=0.8):
        ctl("tap", self.device, x, y)
        time.sleep(delay)

    def swipe(self, x, y, end_x, end_y, duration=330):
        ctl("swipe", self.device, x, y, end_x, end_y, duration)
        time.sleep(1.3)

    def phone(self, *methods, pair=False, keep_detail=False):
        info = ctl("info", self.device).splitlines()
        addr = next(line.split()[-1] for line in info if line.startswith("bt addr"))
        key = next(line.split()[-1] for line in info if line.startswith("bound:"))
        proc = subprocess.Popen([BRIDGE, str(self.runtime["bluetoothPort"]), key, self.work / "peer", *methods],
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                                env=dict(os.environ, MAB_BAND=addr, MAB_SPP_CHANNEL="5"))
        try:
            if pair:
                for _ in range(15):
                    if proc.poll() is not None:
                        break
                    time.sleep(1)
                    self.wake()
                    # The right approval button is blue. Do not retain a pairing screenshot.
                    path = self.work / "pair.png"
                    ctl("screenshot", self.device, path)
                    rows, bpp = png_rows(path)
                    if rows[455][343 * bpp + 2] > 200 and rows[455][343 * bpp] < 80:
                        self.tap(311, 460)
                        break
            deadline = time.monotonic() + 240
            while True:
                try:
                    out, _ = proc.communicate(timeout=2 if keep_detail else 240)
                    break
                except subprocess.TimeoutExpired:
                    if not keep_detail or time.monotonic() >= deadline:
                        raise
                    # A fresh SPP session can outlast the screen timeout.
                    # The lifecycle label on the detail page is inert.
                    self.tap(151, 215, 0.1)
        except subprocess.TimeoutExpired:
            raise RuntimeError("AstroBox timeout. Check the RW6 companion SPP channel (5)") from None
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()
        require(proc.returncode == 0, "AstroBox failed. Check the pairing UI and RW6 SPP channel (5)")
        return results(out, len(methods))

    def state(self, module=None, state=None, *, keep_detail=False, error=0, stage=0):
        modules, info, status = self.phone("canopusModules", "canopusDeviceInfo", "status",
                                           keep_detail=keep_detail)
        link = status["bridge"]
        require(link["encrypted"] and link["sppOpen"] and link["rfcommChannel"] == 5,
                "Missing encrypted companion SPP link on channel 5")
        # The companion exposes the signed Supervisor error as a wire u32.
        code = info["errorCode"]
        if code >= 1 << 31:
            code -= 1 << 32
        flags = info["flags"]
        require(info["targetId"] == TARGET and not info["safeMode"] and code == error
                and (flags & 255) == stage
                and info["moduleCount"] == len(modules) and info["requestSlots"] == info["hostWindow"] == 16,
                f"Unexpected CPC2 status (error={code}, registry stage={flags & 255})")
        actual = [(m["moduleId"], m["state"], m["activationError"]) for m in modules]
        expected = [(module, state, 0)] if module else []
        require(actual == expected, f"Expected {expected}, got {actual}")
        self.current["cpc2"].append(dict(modules=actual, encrypted=link["encrypted"],
                                        channel=link["rfcommChannel"], safe_mode=info["safeMode"],
                                        error=code, registry_flags=flags, window=info["hostWindow"]))
        print("CPC2", actual, f"error={code} flags={flags:#x} window={info['hostWindow']} encrypted=true channel=5")

    def change(self, module, *actions, expect_failure=False):
        # A successful bridge call alone says nothing about the device result.
        commands = {
            "enable": ("canopusSetEnabled", {"enabled": True}, 3, 8),
            "disable": ("canopusSetEnabled", {"enabled": False}, 4, 8),
            "remove": ("canopusRemove", {}, 5, 8),
            "activate": ("canopusActivate", {}, 11, 5),
        }
        ops = [commands[action] for action in actions]
        replies = self.phone(*(request(name, module=module, **args) for name, args, _, _ in ops))
        for (_, _, opcode, expected), reply in zip(ops, replies, strict=True):
            require(isinstance(reply, dict), "Rebuild AstroBoxBridge with mirage-canopus-receipts.patch")
            require(reply["opcode"] == opcode and reply["requestId"] > 0 and
                    reply["result"] == (6 if expect_failure else expected),
                    f"Unexpected CPC2 response for opcode {opcode}: {reply.get('result')}")
            entry = {k: reply[k] for k in ("opcode", "requestId", "result")}
            self.current.setdefault("receipts", []).append(dict(module=module, **entry))
            print("CPC2 receipt", module, entry)

    def setup(self):
        self.shot("onboarding")
        for _ in range(3):
            self.tap(216, 447, 1.3)
        self.shot("stock")
        face = self.work / "installer.bin"
        installed, _ = self.phone(request("install", path=str(face), kind="watchface"),
                                  request("setWatchface", id=FACE_ID), pair=True)
        require(installed["ok"] and installed["watchfaceId"] == FACE_ID
                and installed["bytes"] == face.stat().st_size, "Installer delivery failed")
        time.sleep(2)
        self.wake()

    def run_face(self, *, expect_error=False):
        before = self.shot("installer")
        require(min(before(40, 110)) > 60 and min(before(20, 237)) > 20 and max(before(20, 288)) < 10,
                "Installer action missing. Check Facetory Lua layout support")
        self.tap(214, 237, 1.4)
        for _ in range(6):
            self.tap(216, 29, 1.4)  # keep the installer UI owner awake
            done = self.shot("install-error" if expect_error else "installed")
            if expect_error:
                # The installer shows a red failure step and result in its log.
                ink = sum(r > 205 and g < 126 and b < 126 for y in range(292, 380)
                          for x in range(13, 401) for r, g, b in (done(x, y),))
                if ink > 500:
                    break
                continue
            red, green, _ = done(217, 22)
            if red > 190 and green < 90 and min(done(20, 288)) > 8:
                break
        else:
            raise RuntimeError("Missing installer error" if expect_error else "Missing installer notification")
        time.sleep(1)

    def deliver(self, package, module):
        path = self.work / f"{package}.canopus"
        receipt, = self.phone(request("install", kind="canopus", path=str(path)))
        require(receipt["ok"] and receipt["targetId"] == TARGET and receipt["moduleId"] == module
                and receipt["bytes"] == path.stat().st_size, f"Bad delivery receipt for {module}")
        self.current["delivery"] = {k: receipt[k] for k in ("ok", "moduleId", "targetId", "bytes")}
        self.state(module, 3)

    def detail(self, *, inspect_device=False):
        self.wake()
        ctl("button", self.device, "home")
        time.sleep(1.1)
        top = self.shot("launcher-top")
        if top(70, 347)[2] > 200 and top(70, 347)[0] < 80:
            self.tap(216, 452, 1.3)
        self.swipe(217, 448, 218, 64, 360)
        icon = self.shot("launcher")
        require(min(icon(162, 220)) > 220, "Missing Manager launcher icon")
        self.tap(162, 259, 1.4)
        overview = self.shot("manager")
        if inspect_device:
            # Device Info and Modules borrow the same page context. Exercise
            # its destruction and reuse before opening the module list.
            self.tap(155, 228, 1.3)
            info = self.shot("device-info")
            require(sum(min(info(x, y)) > 140 for y in range(300, 480)
                        for x in range(18, 360)) > 500, "Missing device detail rows")
            self.swipe(202, 446, 202, 106)
            scrolled = self.shot("device-info-bottom")
            require(any(info(x, y) != scrolled(x, y) for y in range(110, 460)
                        for x in range(20, 290)), "Device Info did not scroll")
            self.tap(51, 36, 1.4)
            resumed = self.shot("overview-restored")
            require(all(overview(x, y) == resumed(x, y) for y in range(80, 480)
                        for x in range(8, 424)), "Manager overview was not restored")
        self.tap(151, 115)
        self.shot("modules")
        self.tap(157, 117)
        self.shot("detail")

    def confirm(self, y, action):
        self.tap(204, y, 1)
        self.shot(action + "-confirm")
        self.tap(216, 453, 1.6)
        self.shot(action)

    def pages(self):
        self.detail(inspect_device=True)
        self.confirm(334, "enable")
        self.state("ui_demo", 5, keep_detail=True)
        self.confirm(334, "activate")
        self.state("ui_demo", 9, keep_detail=True)
        self.tap(204, 334, 1.6)
        self.shot("demo")
        self.tap(365, 266)
        for point in ((113, 369), (283, 377), (388, 371)):
            self.tap(*point)
        self.shot("three-clicks")
        self.tap(143, 458)
        self.shot("level-two")
        self.tap(51, 36)
        self.shot("title-pop")
        self.tap(51, 36, 1.3)
        self.shot("title-close")
        self.tap(204, 334, 1.6)
        self.tap(143, 458)
        self.shot("second-open")
        for name in ("swipe-pop", "swipe-close"):
            self.swipe(3, 260, 403, 257)
            self.shot(name)
        self.state("ui_demo", 9)
        self.shutdown()
        probe = self.read("m.ui_demo/ui_probe.txt").decode().splitlines()
        require(probe == EXPECTED_PROBE, f"Unexpected UI events: {probe}")
        self.current["probe"] = probe
        print("Verified all 12 UI events including title and gesture navigation")

    def restart(self, *expected):
        self.boot()
        self.run_face()
        self.state(*expected)

    def open_ui(self, package, module):
        self.deliver(package, module)
        self.change(module, "enable", "activate")
        self.state(module, 9)
        self.detail()
        self.tap(204, 334, 1.5)

    def lab(self):
        import native_ui_v2
        import ui_pages

        class WatchPanel(Band11):
            device = self.device
            size = (432, 514)
            level2_back = (51, 36)

        self.open_ui("native-ui-lab", "native_ui_lab")
        self.shot("lab")
        previous = ui_pages.P
        try:
            ui_pages.P = WatchPanel
            native_ui_v2.lab(ui_pages.Shots(self.shots))
        finally:
            ui_pages.P = previous
        self.state("native_ui_lab", 9)
        self.shutdown()
        probe = self.read("m.native_ui_lab/ui_probe.txt").decode().splitlines()
        self.current["probe"] = probe
        try:
            caps, gated = native_ui_v2.validate_lab(probe)
        except RuntimeError:
            print("Native UI events", probe)
            raise
        require(not gated, f"Unexpected gated lab cases: {gated}")
        updated = self.shots / "02-lab-card-updated.png"
        background = pixel(updated, 240, 178)
        require(background == (42, 64, 34) and pixel(updated, 200, 118) == background and
                pixel(updated, 200, 80)[2] > 190, "Incorrect card opacity or duplicate heading border")
        require(pixel(self.shots / "03-lab-card-reset.png", 240, 178) == (0, 0, 0),
                "Card kept a local background after reset")
        self.current.update(ui_capabilities=caps, gated=gated, card_rgb=background)
        print(f"Native UI Lab: {len(probe)} events, gated={gated} (Mirage only)")

    def gallery(self):
        self.open_ui("ui-gallery", "ui_gallery")
        self.shot("gallery")

        def enter(y, scroll=False):
            if scroll:
                self.swipe(205, 442, 215, 110)
            self.tap(180, y, 1.3)

        def back():
            self.tap(51, 36, 1.3)

        enter(125)
        for y in (227, 333, 442):
            self.tap(368, y)
        self.shot("form")
        self.swipe(203, 448, 206, 69)
        self.tap(333, 200)
        self.tap(207, 327)
        self.shot("radio")
        back()

        enter(225)
        start = self.shot("progress-start")
        for _ in range(3):
            self.tap(183, 272)
        end = self.shot("progress-end")
        require(start(40, 185)[2] < 100 and end(40, 185)[2] > 180 and end(300, 185)[2] < 100,
                "Progress bar did not fill after three clicks")
        back()
        enter(335)
        self.shot("text")
        back()
        enter(435)
        icon = self.shot("image")
        require(min(icon(48, 89)) > 210 and max(icon(48, 111)) < 180, "Missing Manager image")
        back()

        enter(225, scroll=True)
        for name, y in (("cancel", 355), ("ok", 451)):
            self.tap(180, 122, 1.3)
            self.shot("dialog-" + name)
            self.tap(215, y, 1.3)
        back()
        enter(332, scroll=True)
        style = self.shot("style")
        self.tap(53, 121)
        self.tap(195, 236)
        back()
        enter(437, scroll=True)
        self.shot("self-closed")
        self.state("ui_gallery", 9)
        self.shutdown()
        probe = self.read("m.ui_gallery/ui_probe.txt").decode().splitlines()
        require(probe == GALLERY_TITLE_BACK, f"Unexpected Gallery events: {probe}")
        self.current["probe"] = probe
        require(min(style(188, 115)) > 20 and max(style(320, 115)) < 10,
                "The narrow example row has the wrong width")
        danger_ink = sum(style(x, y) == (255, 92, 92)
                         for y in range(194, 230) for x in range(20, 170))
        require(danger_ink > 400, "Missing destructive action color on the primary label")
        self.current["danger_label_rgb_pixels"] = danger_ink
        print(f"PASS: six Gallery pages, {len(probe)} ordered events and self-close (Mirage only)")

    def services(self):
        self.deliver("all-services-test", "services_test")
        self.change("services_test", "enable")
        self.state("services_test", 5)
        self.change("services_test", "activate")
        self.state("services_test", 9)
        self.wake()
        self.swipe(215, 32, 215, 462)
        screen = self.shot("notifications")
        # The notification centre shows two copies of the service message. Compare
        # the module name and body separately, excluding the timestamp and icons.
        for top, bottom in ((35, 82), (92, 131)):
            region = [(x, y) for y in range(top, bottom) for x in range(30, 270)]
            require(sum(min(screen(x, y)) > 200 for x, y in region) > 450 and
                    all(screen(x, y) == screen(x, y + 242) for x, y in region),
                    "Missing or inconsistent service notifications")
        for restored in (False, True):
            if restored:
                self.restart("services_test", 9)
            time.sleep(5)
            self.shutdown()
            report = self.read("m.services_test/test_report.txt").decode()
            probe = self.read("m.services_test/probe.txt").decode()
            passed, total, skips = validate_report(report, probe, EXPECTED_SKIPS)
            require(total == 29, f"Expected 29 service checks, got {total}")
            require("[PASS] Haptics: preset click & cancel" in report, "Missing RW6 preset test")
            self.current["service_results"] = [line for line in report.splitlines()
                                               if line.startswith(("[PASS]", "[SKIP]", "SUMMARY:"))]
            print(f"Services {passed}/{total} passed, {skips} skipped", sorted(EXPECTED_SKIPS))
            if restored:
                require(self.read("m.services_test/kv_reboot.txt") == b"KV_REBOOT_PASS\n", "KV restore failed")
            else:
                files = ctl("fs", "ls", self.device, "nand_data", "/canopus/m.services_test")
                require("kv_reboot.txt" not in files, "KV marker already present before restart")
            self.current["kv_reboot_marker"] = restored
            inbox = ctl("fs", "ls", self.device, "nand_data", "/canopus/inbox")
            require("ui_demo" not in inbox and ".next" not in inbox, "Stale inbox files")

    def portable(self):
        module = "hello_portable"
        self.deliver("hello-portable", module)
        self.change(module, "enable")
        self.state(module, 5)
        self.shutdown()

        # In this disposable library, leave only the backup at a recognized
        # path. No Activate is sent. Restore must load the shared ABI-2 ELF.
        ctl("fs", "mv", self.device, "nand_data", "/canopus/registry.bin", "/canopus/primary.saved")
        files = ctl("fs", "ls", self.device, "nand_data", "/canopus")
        require("registry.bin" not in files and "registry.bak" in files and "primary.saved" in files,
                "Could not isolate the registry backup")
        require(self.read("primary.saved") == self.read("registry.bak"), "Backup changed before restore")
        self.restart(module, 9)
        self.current["restore_source"] = "registry.bak"
        self.change(module, "disable")
        self.state(module, 14)
        self.shutdown()
        activations = self.read("m.hello_portable/activations")
        require(activations == (1).to_bytes(4, "little"), "Portable activation counter mismatch")
        self.current["activations"] = int.from_bytes(activations, "little")

        self.restart(module, 3)
        self.change(module, "remove")
        self.state(module, 20)
        self.shutdown()
        self.restart()
        self.shutdown()
        inbox = ctl("fs", "ls", self.device, "nand_data", "/canopus/inbox")
        require(module not in inbox and ".next" not in inbox, "Portable package remains in inbox")
        print("PASS: portable ELF activated on restore, disabled and removed over CPC2 (Mirage only)")

    def recovery(self):
        module = "hello_portable"
        self.deliver("hello-portable", module)
        self.shutdown()
        original = self.read("registry.bin")

        def move(old, new):
            ctl("fs", "mv", self.device, "nand_data", "/canopus/" + old, "/canopus/" + new)

        # The offline test volume belongs exclusively to this disposable watch.
        # A directory blocks the temp open. At the final path, NuttX instead
        # moves registry.tmp *inside* it and reports a successful rename.
        for name, error, stage in (("registry.tmp", -12, 1), ("registry.bin", -17, 6)):
            primary = "registry.bin"
            if name == primary:
                primary = "primary.saved"
                move(name, primary)
            ctl("fs", "mkdir", self.device, "nand_data", "/canopus/" + name)
            self.boot()
            self.run_face(expect_error=True)
            self.state(module, 3, error=error, stage=stage)
            self.change(module, "enable", expect_failure=True)
            self.state(module, 3, error=error, stage=stage)
            self.stop_and_verify_image()
            require(self.read(primary) == self.read("registry.bak") == original,
                    f"Failed enable changed the committed registry during {name} collision")
            self.current.update(directory_collision=name, committed_registry_sha256=hashlib.sha256(original).hexdigest(),
                                primary_preserved=True, backup_preserved=True)
            if name == "registry.bin":
                nested = self.read("registry.bin/registry.tmp")
                require(len(nested) == 784 and nested[:4] == b"CDR1" and nested != original,
                        "Missing misplaced rename result")
                self.current["nested_tmp_sha256"] = hashlib.sha256(nested).hexdigest()
            move(name, "rename.fault" if name == "registry.bin" else "open.fault")
            if name == "registry.bin":
                move(primary, name)

        self.restart(module, 3)
        self.change(module, "enable")
        self.state(module, 5)
        self.shutdown()
        require(self.read("registry.bin") != original, "Successful retry did not update the registry")
        self.restart(module, 9)
        self.shutdown()
        activations = self.read("m.hello_portable/activations")
        require(activations == (1).to_bytes(4, "little"), "Failed intents must not activate on restart")
        self.current["activations"] = int.from_bytes(activations, "little")
        print("PASS: open and final-path failures rolled back, retry activated exactly once (Mirage only)")

    def run(self, scenario):
        self.boot()
        self.setup()
        self.run_face()
        self.state()
        if scenario == "lab":
            self.lab()
            return
        if scenario == "gallery":
            self.gallery()
            return
        if scenario == "portable":
            self.portable()
            return
        if scenario == "recovery":
            self.recovery()
            return
        self.deliver("ui-demo", "ui_demo")
        self.pages()
        for active, action, pending in ((9, "disable", 14), (3, "remove", 20)):
            self.restart("ui_demo", active)
            self.detail()
            self.confirm(440, action)
            self.state("ui_demo", pending)
            self.shutdown()
        self.restart()
        self.services()
        print(f"PASS: {self.boots} explicit boots, UI lifecycle and service restore (Mirage only)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--ota", type=Path, default=os.getenv(f"CANOPUS_RW6_{VERSION}_OTA") or os.getenv("CANOPUS_FW_OTA_DIR"))
    parser.add_argument("--shots", type=Path, help="Save screenshots in a new subdirectory")
    scenario = parser.add_mutually_exclusive_group()
    scenario.add_argument("--gallery", action="store_const", const="gallery", dest="scenario",
                          help="Run the separate six-page UI Gallery scenario")
    scenario.add_argument("--lab", action="store_const", const="lab", dest="scenario",
                          help="Exercise native layout, virtual scrolling, pointer capture and UI posts")
    scenario.add_argument("--portable", action="store_const", const="portable", dest="scenario",
                          help="Exercise the shared ABI-2 ELF and companion lifecycle on cold boots")
    scenario.add_argument("--recovery", action="store_const", const="recovery", dest="scenario",
                          help="Verify registry write and rename failures, rollback and retry")
    parser.add_argument("--capture", type=Path, help="Write verified, non-identifying emulator observations as JSON")
    args = parser.parse_args()
    ota = args.ota.expanduser() if args.ota else None
    if ota and ota.is_dir():
        ota /= ARCHIVE["name"]
    required = [MIRAGECTL, BRIDGE, CANOPUS]
    if VERSION == '031':
        required.append(PACKAGER)
    missing = [str(p) for p in required if not p.is_file()]
    if not ota or not ota.is_file():
        missing.append(f'RW6 .{VERSION} full OTA')
    if missing:
        print('Skipping, missing: ' + ', '.join(missing))
        return 77
    check_file(ota, ARCHIVE)
    with tempfile.TemporaryDirectory(prefix="canopus-p65-") as tmp:
        work = Path(tmp)
        shots = args.shots / work.name if args.shots else work / "shots"
        shots.mkdir(parents=True)
        if args.shots:
            print("Screenshots", shots)
        packages = {"lab": ("native-ui-lab",), "gallery": ("ui-gallery",),
                    "portable": ("hello-portable",), "recovery": ("hello-portable",),
                    None: ("ui-demo", "all-services-test")}
        build(work, packages[args.scenario])
        watch = Watch(work, shots)
        watch.create(ota.resolve())
        try:
            watch.run(args.scenario)
            if args.capture:
                watch.capture["finished_at"] = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())
                watch.capture["screens"] = {p.name: fingerprint(p)["sha256"] for p in sorted(shots.glob("*.png"))}
                with args.capture.open("x", encoding="utf-8") as out:
                    json.dump(watch.capture, out, indent=2)
                    out.write("\n")
        finally:
            if watch.running:
                ctl("shutdown", watch.device)
    return 0


if __name__ == "__main__":
    sys.exit(main())
