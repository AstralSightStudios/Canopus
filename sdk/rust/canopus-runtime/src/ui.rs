//! Module UI pages hosted by the Manager (ADR-CAN-010), plus UI-thread tasks.
//! The callbacks and tree builder use the C ABI in `canopus_services.h`.

use canopus_abi::*;
use core::ffi::c_void;
use core::mem::{offset_of, size_of};

/// The UI object, or `-22` for a null context and `-38` when UI is absent.
fn object(ctx: *const CanopusContext) -> Result<*const CanopusUiObj, i32> {
    if ctx.is_null() {
        return Err(-22);
    }
    const REQUIRED: usize = offset_of!(CanopusContext, ui) + size_of::<*const CanopusUiObj>();
    if (unsafe { (*ctx).struct_size } as usize) < REQUIRED {
        return Err(-38);
    }
    let object = unsafe { (*ctx).ui };
    if object.is_null() { Err(-38) } else { Ok(object) }
}

/// Registers (or replaces) the module's page entry. `-38` where the build has no
/// Manager UI, `-22` for a malformed entry.
pub fn set_entry(ctx: *const CanopusContext, entry: &UiEntryV1) -> Result<(), i32> {
    let object = object(ctx)?;
    let rc = unsafe { ((*object).set_entry)(ctx as *const ContextV1, entry) };
    if rc < 0 { Err(rc) } else { Ok(()) }
}

/// Registers a Manager subtitle by module string ID (including zero). Older
/// Supervisors and missing, empty or oversized translations use `entry.label`.
///
/// # Safety
/// `ctx` must be null or a live Supervisor context on the owner task. The
/// fallback label must be null or a valid C string. Registered callbacks and
/// their user data must remain valid until the entry is removed or replaced.
pub unsafe fn set_localized_entry(
    ctx: *const CanopusContext,
    entry: &UiEntryV1,
    label_id: u32,
) -> Result<(), i32> {
    let ui = object(ctx)?;
    const REQUIRED: usize = offset_of!(CanopusContext, set_localized_entry) + size_of::<usize>();
    let register = if (unsafe { (*ctx).struct_size } as usize) >= REQUIRED {
        unsafe { (*ctx).set_localized_entry }
    } else {
        None
    };
    let rc = match register {
        Some(register) => unsafe { register(ctx.cast(), entry, label_id) },
        None => unsafe { ((*ui).set_entry)(ctx.cast(), entry) },
    };
    if rc < 0 { Err(rc) } else { Ok(()) }
}

/// Removes the entry; an open page of this module is closed first.
pub fn clear_entry(ctx: *const CanopusContext) -> Result<(), i32> {
    let object = object(ctx)?;
    let rc = unsafe { ((*object).set_entry)(ctx as *const ContextV1, core::ptr::null()) };
    if rc < 0 { Err(rc) } else { Ok(()) }
}

/// Finishes the caller's open page; `Err(-16)` when it has none.
pub fn close_page(ctx: *const CanopusContext) -> Result<(), i32> {
    let object = object(ctx)?;
    let rc = unsafe { ((*object).close_page)(ctx as *const ContextV1) };
    if rc < 0 { Err(rc) } else { Ok(()) }
}

/// Queues a task on the UI heartbeat. Repeating the same task coalesces;
/// another pending callback returns `-16`. Unloading cancels queued work.
pub fn post(ctx: *const CanopusContext, callback: CbUiTask, user_data: *mut c_void) -> Result<(), i32> {
    let object = object(ctx)?;
    let rc = unsafe { ((*object).post)(ctx as *const ContextV1, callback, user_data) };
    if rc < 0 { Err(rc) } else { Ok(()) }
}

/// Applies a generation-checked native UI control operation.
///
/// # Safety
/// `ui` must be the live page context and `out` must match the operation's
/// output record (or be null for operations with no output).
pub unsafe fn control(
    ctx: *const CanopusContext,
    ui: *mut c_void,
    generation: u32,
    key: u32,
    op: u32,
    a: i32,
    b: i32,
    out: *mut c_void,
) -> Result<(), i32> {
    let object = object(ctx)?;
    let rc = unsafe { ((*object).control)(ui, generation, key, op, a, b, out) };
    if rc < 0 { Err(rc) } else { Ok(()) }
}
