//! Xiaomi Band 9 (3.1.35) private backend — VFS, clock, errno and the
//! Bluelet-side allocator/queue used as the module work loop.
//!
//! Only the surface the Lyra player needs is implemented. Bluetooth discovery,
//! L2CAP, SDP and native UI stay unimplemented and fail closed: Band 9 uses the
//! Bluelet stack, which is not the Band 10/11 ABI.
#![allow(non_camel_case_types)]
macro_rules! call {
    ($symbol:ident, $ty:ty $(, $arg:expr)*) => {{
        let f: $ty = unsafe { core::mem::transmute(fw::canopus_thumb_callable(fw::$symbol)) };
        unsafe { f($($arg),*) }
    }};
}

use canopus_target_generated as fw;
use core::ffi::c_void;
pub use fw::{canopus_identity_guard, stock_timespec_t};

pub const TARGET_ID: &str = "xiaomi-band-9-3.1.35";
pub const SELECTED_TARGET_ID: &str = TARGET_ID;
pub const ERR_UNSUPPORTED: i32 = -38;

pub fn capabilities() -> &'static [&'static str] {
    &["identity-guard", "clock.gettime", "vfs"]
}

pub const O_RDONLY: i32 = 1;
pub const O_RDWR: i32 = 3;

pub unsafe fn nuttx_open(path: *const u8, flags: i32) -> i32 {
    call!(
        CANOPUS_FW_OPEN_CALLABLE,
        unsafe extern "C" fn(*const u8, i32) -> i32,
        path,
        flags
    )
}
pub unsafe fn nuttx_close(fd: i32) -> i32 {
    call!(
        CANOPUS_FW_CLOSE_CALLABLE,
        unsafe extern "C" fn(i32) -> i32,
        fd
    )
}
pub unsafe fn nuttx_read(fd: i32, buffer: *mut c_void, count: u32) -> i32 {
    call!(
        CANOPUS_FW_READ_CALLABLE,
        unsafe extern "C" fn(i32, *mut c_void, u32) -> i32,
        fd,
        buffer,
        count
    )
}
pub unsafe fn nuttx_write(fd: i32, buffer: *const c_void, count: u32) -> i32 {
    call!(
        CANOPUS_FW_WRITE_CALLABLE,
        unsafe extern "C" fn(i32, *const c_void, u32) -> i32,
        fd,
        buffer,
        count
    )
}
pub unsafe fn nuttx_lseek(fd: i32, offset: i64, whence: i32) -> i64 {
    call!(
        CANOPUS_FW_LSEEK_CALLABLE,
        unsafe extern "C" fn(i32, i64, i32) -> i64,
        fd,
        offset,
        whence
    )
}
pub unsafe fn nuttx_ioctl(fd: i32, command: u32, argument: usize) -> i32 {
    call!(
        CANOPUS_FW_IOCTL_CALLABLE,
        unsafe extern "C" fn(i32, u32, usize) -> i32,
        fd,
        command,
        argument
    )
}
pub unsafe fn get_errno() -> i32 {
    let location: *mut i32 = unsafe {
        call!(
            CANOPUS_FW_ERRNO_LOCATION_CALLABLE,
            unsafe extern "C" fn() -> *mut i32
        )
    };
    unsafe { location.read() }
}
pub unsafe fn canopus_fw_clock_gettime(clock: u32, time: *mut stock_timespec_t) -> i32 {
    call!(
        CANOPUS_FW_CLOCK_GETTIME_CALLABLE,
        unsafe extern "C" fn(u32, *mut stock_timespec_t) -> i32,
        clock,
        time
    )
}

// ---- allocator ------------------------------------------------------------
// Band 9 has no verified Bluelet allocator: the recovered `bt_alloc` address
// belongs to the 3.1.32 ABI and faults on first call. Modules that only need
// a resident scratch area get a static bump arena instead.
const BT_ARENA_BYTES: usize = 64 * 1024;

#[repr(C, align(8))]
struct BtArena([u8; BT_ARENA_BYTES]);

static mut BT_ARENA: BtArena = BtArena([0u8; BT_ARENA_BYTES]);
static BT_ARENA_USED: core::sync::atomic::AtomicUsize =
    core::sync::atomic::AtomicUsize::new(0);

pub unsafe fn bt_alloc(size: u32) -> *mut c_void {
    use core::sync::atomic::Ordering;
    let size = size as usize;
    if size == 0 {
        return core::ptr::null_mut();
    }
    let aligned = (size + 7usize) & !7usize;
    let start = BT_ARENA_USED.fetch_add(aligned, Ordering::AcqRel);
    if start + aligned > BT_ARENA_BYTES {
        return core::ptr::null_mut();
    }
    unsafe {
        let base = core::ptr::addr_of_mut!(BT_ARENA).cast::<u8>();
        base.add(start).cast()
    }
}

pub unsafe fn bt_free(_allocation: *mut c_void) {
    // Bump arena: allocations are never reused. Resident modules allocate a
    // fixed set of long-lived objects, so this is a bounded leak.
}
pub unsafe fn bt_timer_add(
    owner: *mut c_void,
    delay_ms: u32,
    event: u8,
    run: *mut c_void,
    argument: *mut c_void,
    _tag: *const u8,
    flags: u32,
) -> u32 {
    call!(
        CANOPUS_FW_BT_TIMER_ADD_CALLABLE,
        unsafe extern "C" fn(*mut c_void, u32, u8, *mut c_void, *mut c_void, u32) -> u32,
        owner,
        delay_ms,
        event,
        run,
        argument,
        flags
    )
}
pub unsafe fn bt_timer_cancel(handle: *mut u32) -> i32 {
    call!(
        CANOPUS_FW_BT_TIMER_CANCEL_CALLABLE,
        unsafe extern "C" fn(*mut u32),
        handle
    );
    0
}
pub type QueueWork = extern "C" fn(i32, i32, *mut c_void) -> i32;
pub unsafe fn bt_queue_external(
    _owner: *mut c_void,
    run: QueueWork,
    _cancel: *mut c_void,
    argument: *mut c_void,
    _event: u8,
) -> i32 {
    // Band 9 has no verified Bluelet work-queue owner: the recovered global
    // holds a flash pointer, not a task context. Run the work inline on the
    // caller's turn instead of posting it to an unknown structure.
    run(0, 0, argument)
}
pub fn bt_queue_free_addr() -> *mut c_void {
    core::ptr::null_mut()
}
pub unsafe fn bt_l2cap_owner() -> *mut c_void {
    // Placeholder handle: only compared for identity, never dereferenced.
    1usize as *mut c_void
}

// ---- LVGL v8 UI facade (Band 9) -------------------------------------------
// Wrappers whose callables exist in this target pack are real; the rest are
// inert stubs so the module links. Inert wrappers are documented in
// lyra-player/PORT_BAND9.md and must be recovered before UI work is trusted.
pub type LvxEventCallback = extern "C" fn(*mut c_void);

pub const STYLE_MISANS_REGULAR_24: usize = 0;
pub const STYLE_MISANS_DEMIBOLD_32: usize = 0;

#[repr(C, packed(4))]
#[derive(Copy, Clone, Debug)]
pub struct firmware_page_descriptor {
    pub parent_descriptor: *mut core::ffi::c_void,   // +0x00
    pub _pad_04: [u8; 12],                            // +0x04
    pub page_name: *mut core::ffi::c_void,            // +0x10
    pub page_id: u16,                                 // +0x14
    pub app_id: u16,                                  // +0x16
    pub flags: u16,                                   // +0x18
    pub _pad_1a: [u8; 2],                             // +0x1a
    pub scheduler_deadline: i32,                      // +0x1c
    pub animation_count: i32,                         // +0x20
    pub lifecycle_state: u8,                          // +0x24
    pub layer: u8,                                    // +0x25
    pub page_kind: u8,                                // +0x26
    pub _pad_27: u8,                                  // +0x27
    pub activity_context: *mut core::ffi::c_void,     // +0x28
    pub root_object: *mut core::ffi::c_void,          // +0x2c
    pub on_signal: *mut core::ffi::c_void,            // +0x30
    pub runtime_default_56: *mut core::ffi::c_void,   // +0x34
    pub _pad_38: [u8; 4],                             // +0x38
    pub registry_prev: *mut core::ffi::c_void,        // +0x3c
    pub registry_next: *mut core::ffi::c_void,        // +0x40
    pub runtime_parent: *mut core::ffi::c_void,       // +0x44
    pub on_create: *mut core::ffi::c_void,            // +0x48
    pub on_resume: *mut core::ffi::c_void,            // +0x4c
    pub on_foreground_data: *mut core::ffi::c_void,   // +0x50
    pub unknown_54: *mut core::ffi::c_void,           // +0x54
    pub on_pause: *mut core::ffi::c_void,             // +0x58
    pub on_destroy: *mut core::ffi::c_void,           // +0x5c
    pub on_ui_destroy: *mut core::ffi::c_void,        // +0x60
    pub extension_callback_100: *mut core::ffi::c_void, // +0x64
    pub extension_callback_104: *mut core::ffi::c_void, // +0x68
    pub extension_callback_108: *mut core::ffi::c_void, // +0x6c
}

pub unsafe fn lvx_object_create(parent: *mut c_void) -> *mut c_void {
    call!(CANOPUS_FW_LV_OBJ_CREATE_CALLABLE, unsafe extern "C" fn(*mut c_void) -> *mut c_void, parent)
}
pub unsafe fn lvx_object_delete(object: *mut c_void) { let _ = object; }
pub unsafe fn lvx_object_remove_style_all(object: *mut c_void) { let _ = object; }
pub unsafe fn lvx_object_set_size(object: *mut c_void, width: i32, height: i32) {
    call!(CANOPUS_FW_LV_OBJ_SET_SIZE_CALLABLE, unsafe extern "C" fn(*mut c_void, i32, i32), object, width, height)
}
pub unsafe fn lvx_object_align(object: *mut c_void, align: u32, x: i32, y: i32) {
    call!(CANOPUS_FW_LV_OBJ_ALIGN_TO_CALLABLE, unsafe extern "C" fn(*mut c_void, *mut c_void, u32, i32, i32), object, core::ptr::null_mut(), align, x, y)
}
pub unsafe fn lvx_align_to(object: *mut c_void, base: *mut c_void, align: u32, x: i32, y: i32) {
    call!(CANOPUS_FW_LV_OBJ_ALIGN_TO_CALLABLE, unsafe extern "C" fn(*mut c_void, *mut c_void, u32, i32, i32), object, base, align, x, y)
}
pub unsafe fn lvx_object_add_flag(object: *mut c_void, flags: u32) {
    call!(CANOPUS_FW_LV_OBJ_ADD_FLAG_CALLABLE, unsafe extern "C" fn(*mut c_void, u32), object, flags)
}
pub unsafe fn lvx_object_clear_flag(object: *mut c_void, flags: u32) {
    call!(CANOPUS_FW_LV_OBJ_CLEAR_FLAG_CALLABLE, unsafe extern "C" fn(*mut c_void, u32), object, flags)
}
pub unsafe fn lvx_set_hidden(object: *mut c_void, hidden: u32) {
    call!(CANOPUS_FW_LV_OBJ_SET_HIDDEN_CALLABLE, unsafe extern "C" fn(*mut c_void, u32), object, hidden)
}
pub unsafe fn lvx_object_move_to_index(object: *mut c_void, index: i32) {
    call!(CANOPUS_FW_LV_OBJ_MOVE_TO_INDEX_CALLABLE, unsafe extern "C" fn(*mut c_void, i32), object, index)
}
pub unsafe fn lvx_object_scroll_to_y(object: *mut c_void, y: i32, anim: u32) {
    call!(CANOPUS_FW_LV_OBJ_SCROLL_TO_Y_CALLABLE, unsafe extern "C" fn(*mut c_void, i32, u32), object, y, anim)
}
pub unsafe fn lvx_object_scroll_by(object: *mut c_void, dx: i32, dy: i32, anim: u32) { let _ = (object, dx, dy, anim); }
pub unsafe fn lvx_object_scroll_to_x(object: *mut c_void, x: i32, anim: u32) { let _ = (object, x, anim); }
pub unsafe fn lvx_object_scroll_x(object: *mut c_void) -> i32 { let _ = object; 0 }
pub unsafe fn lvx_object_scroll_y(object: *mut c_void) -> i32 { let _ = object; 0 }
pub unsafe fn lvx_object_set_scroll_dir(object: *mut c_void, dir: u32) { let _ = (object, dir); }
pub unsafe fn lvx_object_set_scroll_snap_x(object: *mut c_void, snap: u32) { let _ = (object, snap); }
pub unsafe fn lvx_object_set_scroll_snap_y(object: *mut c_void, snap: u32) { let _ = (object, snap); }
pub unsafe fn lvx_object_set_scrollbar_mode(object: *mut c_void, mode: u32) { let _ = (object, mode); }
pub unsafe fn lvx_object_coords(object: *mut c_void) -> [i32; 4] {
    let _ = object;
    [0, 0, 0, 0]
}
pub unsafe fn lvx_object_set_local_style_u32(object: *mut c_void, prop: u32, value: u32, selector: u32) {
    call!(CANOPUS_FW_LV_OBJ_SET_LOCAL_STYLE_PROP_CALLABLE, unsafe extern "C" fn(*mut c_void, u32, u32, u32), object, prop, value, selector)
}
pub unsafe fn lvx_object_set_background_opacity(object: *mut c_void, opacity: u32, selector: u32) {
    call!(CANOPUS_FW_LV_OBJ_SET_STYLE_BG_OPA_CALLABLE, unsafe extern "C" fn(*mut c_void, u32, u32), object, opacity, selector)
}
pub unsafe fn lvx_object_set_content_pad_bottom(object: *mut c_void, value: i32, selector: u32) { let _ = (object, value, selector); }
pub unsafe fn lvx_style_apply(object: *mut c_void, style: *const c_void, a: u32, b: u32) -> i32 { let _ = (object, style, a, b); 0 }
pub unsafe fn lvx_label_create(parent: *mut c_void) -> *mut c_void {
    call!(CANOPUS_FW_LV_LABEL_CREATE_CALLABLE, unsafe extern "C" fn(*mut c_void) -> *mut c_void, parent)
}
pub unsafe fn lvx_label_set_text(label: *mut c_void, text: *const u8) {
    call!(CANOPUS_FW_LV_LABEL_SET_TEXT_CALLABLE, unsafe extern "C" fn(*mut c_void, *const u8), label, text)
}
pub unsafe fn lvx_label_set_long_mode(label: *mut c_void, mode: u32) { let _ = (label, mode); }
pub unsafe fn lvx_label_set_text_align_center(label: *mut c_void) { let _ = label; }
pub unsafe fn lvx_image_create(parent: *mut c_void) -> *mut c_void {
    call!(CANOPUS_FW_LV_IMAGE_CREATE_CALLABLE, unsafe extern "C" fn(*mut c_void) -> *mut c_void, parent)
}
pub unsafe fn lvx_image_set_src(image: *mut c_void, source: *const c_void) {
    call!(CANOPUS_FW_LV_IMAGE_SET_SRC_CALLABLE, unsafe extern "C" fn(*mut c_void, *const c_void), image, source)
}
pub unsafe fn lvx_image_set_scale(image: *mut c_void, x: i32, y: i32) { let _ = (image, x, y); }
pub unsafe fn lvx_event_add(object: *mut c_void, callback: LvxEventCallback, code: u32, user_data: *mut c_void) {
    call!(
        CANOPUS_FW_LV_OBJ_ADD_EVENT_CB_CALLABLE,
        unsafe extern "C" fn(*mut c_void, LvxEventCallback, u32, *mut c_void) -> *mut c_void,
        object,
        callback,
        code,
        user_data
    );
}
pub unsafe fn lvx_event_get_code(event: *mut c_void) -> u32 {
    call!(CANOPUS_FW_LV_EVENT_GET_CODE_CALLABLE, unsafe extern "C" fn(*mut c_void) -> u32, event)
}
pub unsafe fn lvx_event_get_user_data(event: *mut c_void) -> usize {
    call!(CANOPUS_FW_LV_EVENT_GET_USER_DATA_CALLABLE, unsafe extern "C" fn(*mut c_void) -> usize, event)
}
pub unsafe fn lvx_timer_create(callback: LvxEventCallback, period: u32, user_data: *mut c_void) -> *mut c_void {
    call!(
        CANOPUS_FW_LV_TIMER_CREATE_CALLABLE,
        unsafe extern "C" fn(LvxEventCallback, u32, *mut c_void) -> *mut c_void,
        callback,
        period,
        user_data
    )
}
pub unsafe fn lvx_timer_delete(timer: *mut c_void) {
    call!(CANOPUS_FW_LV_TIMER_DEL_CALLABLE, unsafe extern "C" fn(*mut c_void), timer)
}
pub unsafe fn lvx_content_create(parent: *mut c_void) -> *mut c_void {
    // Firmware page-content constructor, not a plain lv_obj_create: the page
    // manager stores its own bookkeeping in the returned object.
    call!(
        CANOPUS_FW_LVX_PAGE_CONTENT_CREATE_CALLABLE,
        unsafe extern "C" fn(*mut c_void) -> *mut c_void,
        parent
    )
}
pub unsafe fn lvx_page_title_create(parent: *mut c_void, text: *const u8) -> *mut c_void {
    call!(
        CANOPUS_FW_LVX_PAGE_TITLE_CREATE_CALLABLE,
        unsafe extern "C" fn(*mut c_void, *const u8, u32, *const ()) -> *mut c_void,
        parent,
        text,
        0u32,
        core::ptr::null()
    )
}
pub unsafe fn activity_navigate(a: u32, b: u32, c: u32, d: u32) -> i32 {
    call!(CANOPUS_FW_PAGE_GOTO_CALLABLE, unsafe extern "C" fn(u32, u32, u32, u32) -> i32, a, b, c, d)
}
pub unsafe fn activity_finish(page: *mut firmware_page_descriptor) -> i32 {
    call!(CANOPUS_FW_PAGE_FINISH_CALLABLE, unsafe extern "C" fn(*mut firmware_page_descriptor) -> i32, page)
}
