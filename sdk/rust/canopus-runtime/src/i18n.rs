//! Module translations from the Supervisor's per-module catalog.

use canopus_abi::*;
use core::ffi::CStr;
use core::mem::{offset_of, size_of};

unsafe fn object(ctx: *const CanopusContext) -> Option<*const CanopusI18nObj> {
    const REQUIRED: usize = offset_of!(CanopusContext, i18n) + size_of::<*const CanopusI18nObj>();
    // Older Supervisors supply only a prefix. Never borrow the full context.
    if ctx.is_null() || (unsafe { (*ctx).struct_size } as usize) < REQUIRED {
        return None;
    }
    let api = unsafe { (*ctx).i18n };
    (!api.is_null()).then_some(api)
}

/// Returns the current `LOCALE_*` value or `LOCALE_UNKNOWN` if unavailable.
///
/// # Safety
/// `ctx` must be null or a live Supervisor context on the module's owner task.
pub unsafe fn locale(ctx: *const CanopusContext) -> u32 {
    match unsafe { object(ctx) } {
        Some(api) => unsafe { ((*api).locale)(ctx.cast()) },
        None => LOCALE_UNKNOWN,
    }
}

/// Auto-loads the catalog and copies the translation, including its NUL, into
/// `out`. Returns an empty string if unavailable or if the whole text won't fit.
/// The returned copy remains valid across catalog changes and release.
///
/// # Safety
/// `ctx` must be null or a live Supervisor context on the module's owner task.
pub unsafe fn tr(ctx: *const CanopusContext, id: u32, out: &mut [u8]) -> &CStr {
    let Some(api) = (unsafe { object(ctx) }) else {
        return c"";
    };
    let text = unsafe { ((*api).tr)(ctx.cast(), id) };
    if text.is_null() {
        return c"";
    }
    for (i, byte) in out.iter_mut().enumerate() {
        // The Supervisor guarantees NUL termination and no invalidation on
        // this task until we call back into it.
        *byte = unsafe { *text.add(i) } as u8;
        if *byte == 0 {
            // We stopped at the first NUL and included it in the copy.
            return unsafe { CStr::from_bytes_with_nul_unchecked(&out[..=i]) };
        }
    }
    c""
}

/// Explicitly loads the catalog, refreshing it if the locale changed.
///
/// # Safety
/// `ctx` must be null or a live Supervisor context on the module's owner task.
/// No raw translation borrowed from the Supervisor may be used after a refresh.
pub unsafe fn load(ctx: *const CanopusContext) -> Result<(), i32> {
    let api = unsafe { object(ctx) }.ok_or(-38)?;
    let rc = unsafe { ((*api).load)(ctx.cast()) };
    if rc < 0 { Err(rc) } else { Ok(()) }
}

/// Releases the module's catalog early. UI close and module cleanup also release it.
///
/// # Safety
/// `ctx` must be null or a live Supervisor context on the module's owner task.
/// No raw translation borrowed from the Supervisor may be used after release.
pub unsafe fn release(ctx: *const CanopusContext) {
    if let Some(api) = unsafe { object(ctx) } {
        unsafe { ((*api).release)(ctx.cast()) };
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use core::ffi::c_char;
    use core::sync::atomic::{AtomicBool, Ordering};

    static RELEASED: AtomicBool = AtomicBool::new(false);

    unsafe extern "C" fn current(_: *const ContextV1) -> u32 {
        LOCALE_ZH_TW
    }

    unsafe extern "C" fn lookup(ctx: *const ContextV1, id: u32) -> *const c_char {
        if id == 7 {
            unsafe { (*ctx.cast::<CanopusContext>()).module_id }
        } else {
            c"".as_ptr()
        }
    }

    unsafe extern "C" fn refresh(_: *const ContextV1) -> i32 {
        -5
    }

    unsafe extern "C" fn free(_: *const ContextV1) {
        RELEASED.store(true, Ordering::Relaxed);
    }

    static API: CanopusI18nObj = CanopusI18nObj {
        locale: current,
        tr: lookup,
        load: refresh,
        release: free,
    };

    #[test]
    fn missing_or_truncated_field_is_unavailable() {
        let mut ctx: CanopusContext = unsafe { core::mem::zeroed() };
        ctx.struct_size = size_of::<CanopusContext>() as u32;
        unsafe {
            assert_eq!(locale(&ctx), LOCALE_UNKNOWN);
            ctx.i18n = &API;
            ctx.module_id = c"hidden".as_ptr();
            ctx.struct_size = (offset_of!(CanopusContext, i18n) + size_of::<usize>() - 1) as u32;
            assert_eq!(locale(&ctx), LOCALE_UNKNOWN);
            assert_eq!(load(&ctx), Err(-38));
            assert!(tr(&ctx, 7, &mut [0; 8]).is_empty());
            release(core::ptr::null());
        }
    }

    #[test]
    fn translation_is_a_complete_copy_independent_of_the_catalog() {
        let mut ctx: CanopusContext = unsafe { core::mem::zeroed() };
        ctx.struct_size = size_of::<CanopusContext>() as u32;
        ctx.i18n = &API; // No service version table required.
        ctx.module_id = c"開關".as_ptr();
        let mut buf = [0xff; 7];
        unsafe {
            assert_eq!(locale(&ctx), LOCALE_ZH_TW);
            assert!(tr(&ctx, 0, &mut buf).is_empty());
            assert!(tr(&ctx, 7, &mut buf[..6]).is_empty());
            let copy = tr(&ctx, 7, &mut buf);
            assert_ne!(copy.as_ptr(), ctx.module_id);
            assert_eq!(load(&ctx), Err(-5));
            release(&ctx);
            assert!(RELEASED.load(Ordering::Relaxed));
            assert_eq!(copy, c"開關");
        }
    }
}
