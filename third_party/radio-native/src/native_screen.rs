// SPDX-License-Identifier: GPL-3.0-or-later
// Modified for Custom Radio on 2026-12-12 and 2026-12-13.
//! Native Settings tabs and widgets for the Custom Radio profile.

use std::cell::UnsafeCell;
use std::ffi::{c_char, c_void};
use std::mem::offset_of;
use std::sync::atomic::{AtomicBool, AtomicU8, AtomicU32, AtomicU64, AtomicUsize, Ordering};
use std::sync::{Mutex, OnceLock};

// `settings screen` detours: prologues verified against the supported executable (0 RIP-relative).
pub(crate) const RVA_FILL_TABS: usize = 0x023A_5590;
pub(crate) const PROLOGUE_FILL_TABS: &[u8] = &[
    0x56, 0x57, 0x48, 0x83, 0xEC, 0x58, 0x48, 0x89, 0xCE, 0x48, 0x81, 0xC1, 0xD8, 0x0E, 0x00, 0x00,
];
pub(crate) const RVA_FILL_ROWS: usize = 0x0239_D470;
pub(crate) const PROLOGUE_FILL_ROWS: &[u8] = &[
    0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x56, 0x57, 0x55, 0x53, 0x48, 0x81, 0xEC, 0xB8,
    0x01, 0x00, 0x00,
];
pub(crate) const RVA_SCREEN_UPDATE: usize = 0x023A_5BF0;
pub(crate) const PROLOGUE_SCREEN_UPDATE: &[u8] = &[
    0x56, 0x48, 0x83, 0xEC, 0x20, 0x80, 0xB9, 0x8C, 0x1B, 0x00, 0x00, 0x01, 0x48, 0x89, 0xCE,
];
pub(crate) const SLOT_SETTINGS_APP_EXIT: u32 = 0x061B_3240; // the settings app exit slot
pub(crate) const EXP_SETTINGS_APP_EXIT: usize = 0x0235_0EC0;

const RVA_CLEAR_CATEGORIES: usize = 0x0599_9FC0;
const RVA_GET_BINDING_CTX: usize = 0x0078_7A40;
const RVA_BIND_CATEGORIES: usize = 0x0038_AB60;
const HASH_SETTINGS_SCREEN_TITLE: u32 = 0x7021_D371;
const BINDING_CATEGORIES_KEY: u32 = 0xB565_DA65;
const DEFAULT_TAB_STYLE: u32 = 0xE4DF_46D5;
type AddCategory = unsafe extern "system" fn(*mut c_void, *const u32, u32, u32, u32);

unsafe fn add_radio_tabs(this: *mut c_void, ids: &[u32], add: AddCategory) {
    for id in ids {
        // The fourth argument supplies the visible title, not a common icon.
        unsafe {
            add(this, id, *id, *id, DEFAULT_TAB_STYLE);
        }
    }
}

// The game sorts both section and item priorities in descending order.
fn priority(index: usize) -> u32 {
    256 - index as u32 // cr_publish caps the entire model at 256 rows
}

const ENABLED: u8 = 0;
const LOCKED: u8 = 1;
const HIDDEN: u8 = 2;

// Our text hashes: `0xC6AD_0000 | slot` (slot = hash & 0x7FF; bit 0x800 flips to make the
// screen fetch a changed text again). Slot 0x07 is the sidebar label (`pause_entries`).
const HASH_PREFIX_MASK: u32 = 0xFFFF_F000;
const HASH_PREFIX: u32 = 0xC6AD_0000;
const HASH_GEN_BIT: u32 = 0x0800;
const HASH_SLOT_MASK: u32 = 0x07FF;
const HASH_TITLE_RADIO: u32 = 0xC6AD_0009;
const FIRST_DYNAMIC_SLOT: u32 = 0x0010;

/// Our row items (trailing metadata `kind`).
const KIND_ROW: u32 = 7;

pub(crate) const SCREEN_NONE: u32 = 0;
pub(crate) const SCREEN_RADIO: u32 = 2;

pub(crate) static ORIG_FILL_TABS: AtomicUsize = AtomicUsize::new(0);
pub(crate) static ORIG_FILL_ROWS: AtomicUsize = AtomicUsize::new(0);
pub(crate) static ORIG_SCREEN_UPDATE: AtomicUsize = AtomicUsize::new(0);
pub(crate) static ORIG_SETTINGS_APP_EXIT: AtomicUsize = AtomicUsize::new(0);
static IMAGE_BASE: AtomicUsize = AtomicUsize::new(0);

static UI_GEN: AtomicU32 = AtomicU32::new(1);
static SUPPRESS_TOGGLE_CALLBACK: AtomicBool = AtomicBool::new(false);
static DIRTY: AtomicBool = AtomicBool::new(false);

/// The screen the next `tab filling` builds (set by `pause_menu` at the launch) and when.
static PENDING_SCREEN: AtomicU32 = AtomicU32::new(SCREEN_NONE);
static PENDING_MS: AtomicU64 = AtomicU64::new(0);
/// The screen the open Settings app shows, and which `settings screen` it is.
static ACTIVE_SCREEN: AtomicU32 = AtomicU32::new(SCREEN_NONE);
static ACTIVE_MENU: AtomicUsize = AtomicUsize::new(0);
static CLOCK: OnceLock<std::time::Instant> = OnceLock::new();

fn now_ms() -> u64 {
    CLOCK
        .get_or_init(std::time::Instant::now)
        .elapsed()
        .as_millis() as u64
}

#[cfg(not(test))]
unsafe extern "C" {
    fn cr_vise_activate() -> bool;
    fn cr_vise_return() -> bool;
}

#[unsafe(no_mangle)]
pub extern "C" fn cr_request_settings() {
    if crate::READY.load(Ordering::Acquire) && crate::pause_entries::official() {
        crate::pause_entries::cr_cancel_sidebar_return();
        // Selection after a host rebuild supersedes any abandoned session.
        if ACTIVE_SCREEN.swap(SCREEN_NONE, Ordering::AcqRel) == SCREEN_RADIO {
            crate::enqueue(2, 0, 0, 0);
            CATEGORY.store(0, Ordering::Release);
            ACTIVE_MENU.store(0, Ordering::Release);
            *screen_lock() = None;
        }
        request(SCREEN_RADIO);
    }
}

// VISE lends the event only for the duration of its callback. Pass through
// everything the original native widgets should handle, including root Back.
#[unsafe(no_mangle)]
pub unsafe extern "C" fn cr_settings_input(event: *mut c_void) -> bool {
    crate::READY.load(Ordering::Acquire)
        && crate::pause_entries::official()
        && unsafe { radio_input(event) }
}

fn claim_page() -> bool {
    #[cfg(not(test))]
    if crate::pause_entries::official() {
        return unsafe { cr_vise_activate() };
    }
    true
}

fn release_page() -> bool {
    #[cfg(not(test))]
    if crate::pause_entries::official() {
        return unsafe { cr_vise_return() };
    }
    true
}

/// Asks the next Settings screen to be ours (`SCREEN_RADIO`).
pub(crate) fn request(screen: u32) {
    PENDING_MS.store(now_ms().max(1), Ordering::Release);
    PENDING_SCREEN.store(screen, Ordering::Release);
}

fn take_pending() -> u32 {
    let screen = PENDING_SCREEN.swap(SCREEN_NONE, Ordering::AcqRel);
    let at = PENDING_MS.load(Ordering::Acquire);
    if screen != SCREEN_NONE && now_ms().saturating_sub(at) <= 3_000 {
        screen
    } else {
        SCREEN_NONE
    }
}

/// Our labels for `the text lookup` (called by `pause_entries`'s hook): every `0xC6AD_0xxx` hash
/// but the sidebar label, and the Settings screen's title while ours is shown.
pub(crate) fn text_for(hash: u32) -> Option<*const c_char> {
    if (hash & HASH_PREFIX_MASK) == HASH_PREFIX {
        return Some(get_text(hash));
    }
    if hash == HASH_SETTINGS_SCREEN_TITLE && ACTIVE_SCREEN.load(Ordering::Acquire) == SCREEN_RADIO {
        return Some(get_text(HASH_TITLE_RADIO));
    }
    None
}

fn static_text(hash: u32) -> Option<*const c_char> {
    match hash & !HASH_GEN_BIT {
        HASH_TITLE_RADIO => Some(c"FortuN Enhanced Radio".as_ptr()),
        _ => None,
    }
}

// ---------------------------------------------------------------- the screen's rows

/// The radio model always publishes tabs, sections and rows in the same order.
/// 0 toggle, 1 meter, 2 link button, 3 named choice.
struct Row {
    current: usize,
    count: usize,
    minimum: i32,
    step: i32,
    kind: u32,
    flags: u32,
    visibility: u8,

    token: u32,
    label_slot: u32,
    desc_slot: u32,
}
struct ScreenSection {
    title_slot: u32,
    rows: Vec<usize>,
}
struct ScreenTab {
    cat_id: u32,
    sections: Vec<ScreenSection>,
}
#[derive(Default)]
struct Screen {
    tabs: Vec<ScreenTab>,
    rows: Vec<Row>,
}

static SCREEN: Mutex<Option<Screen>> = Mutex::new(None);
fn screen_lock() -> std::sync::MutexGuard<'static, Option<Screen>> {
    SCREEN.lock().unwrap_or_else(|e| e.into_inner())
}
pub(crate) fn active() -> bool {
    ACTIVE_SCREEN.load(Ordering::Acquire) == SCREEN_RADIO
}
fn build(kind: u32) -> Screen {
    let mut out = Screen::default();
    if kind != SCREEN_RADIO {
        return out;
    }
    let model = crate::SNAPSHOT.lock().unwrap_or_else(|e| e.into_inner());
    let mut next = FIRST_DYNAMIC_SLOT;
    let mut slot = |s: &str| {
        let id = next;
        next += 1;
        set_text(id, s);
        id
    };
    let (mut last_tab, mut last_section) = ("", "");
    let mut overlay = None;
    let mut tab_names = Vec::new();
    for item in model.iter() {
        if item.flags & CHILD != 0 {
            if overlay.is_none() {
                let Some(t) = tab_names.iter().position(|name| name == &item.tab) else {
                    return Screen::default();
                };
                overlay = Some(t);
                out.tabs[t].sections.clear();
            }
        } else if out.tabs.is_empty() || item.tab != last_tab {
            last_tab = &item.tab;
            tab_names.push(item.tab.as_str());
            out.tabs.push(ScreenTab {
                cat_id: HASH_PREFIX | slot(&item.tab),
                sections: Vec::new(),
            });
        }
        let index = overlay.unwrap_or(out.tabs.len() - 1);
        let tab = &mut out.tabs[index];
        if tab.sections.is_empty() || item.section != last_section {
            last_section = &item.section;
            tab.sections.push(ScreenSection {
                title_slot: slot(&item.section),
                rows: Vec::new(),
            });
        }
        tab.sections.last_mut().unwrap().rows.push(out.rows.len());
        out.rows.push(Row {
            current: item.current as usize,
            count: item.max as usize + 1,
            minimum: item.minimum,
            step: item.step,
            kind: item.kind,
            flags: item.flags,
            visibility: match item.availability {
                1 => ENABLED,
                2 => HIDDEN,
                _ => LOCKED,
            },
            token: item.token,
            label_slot: slot(&item.label),
            desc_slot: slot(&item.help),
        });
    }
    out
}

fn row_current(ix: usize) -> i32 {
    screen_lock()
        .as_ref()
        .and_then(|s| s.rows.get(ix))
        .map_or(0, |r| r.current as i32)
}
fn row_visibility(ix: usize) -> u8 {
    screen_lock()
        .as_ref()
        .and_then(|s| s.rows.get(ix))
        .map_or(HIDDEN, |r| r.visibility)
}
fn row_max(ix: usize) -> i32 {
    screen_lock()
        .as_ref()
        .and_then(|s| s.rows.get(ix))
        .map_or(0, |r| (r.count - 1) as i32)
}

fn row_set(ix: usize, to: i32) {
    if !active() {
        return;
    }
    let mut guard = screen_lock();
    let Some(row) = guard.as_mut().and_then(|s| s.rows.get_mut(ix)) else {
        return;
    };
    if row.visibility != ENABLED || to < 0 || to as usize >= row.count || row.current == to as usize
    {
        return;
    }
    if crate::enqueue(
        if matches!(row.kind, 0 | 2) { 3 } else { 4 },
        ix as u32,
        to,
        row.token,
    ) && row.kind != 2
    {
        row.current = to as usize;
    }
    // Buttons have no persisted value.
    DIRTY.store(true, Ordering::Release);
}

// Only a changed subpage needs new native objects. Regular value changes stay in place.
fn subpage(s: &Screen) -> Option<(u32, u32)> {
    s.tabs.iter().find_map(|t| {
        let ix = *t.sections.first()?.rows.first()?;
        let row = &s.rows[ix];
        (row.flags & CHILD != 0).then_some((t.cat_id, row.token))
    })
}
fn refresh_model() -> Option<u32> {
    if !active() || !crate::CHANGED.swap(false, Ordering::AcqRel) {
        return None;
    }
    let fresh = build(SCREEN_RADIO);
    let mut screen = screen_lock();
    let before = screen.as_ref().and_then(subpage);
    let after = subpage(&fresh);
    *screen = Some(fresh);
    UI_GEN.fetch_add(1, Ordering::Release);
    DIRTY.store(true, Ordering::Release);
    if before != after {
        after.or(before).map(|v| v.0)
    } else {
        None
    }
}

fn is_our_category(cat_id: u32) -> bool {
    screen_lock()
        .as_ref()
        .is_some_and(|s| s.tabs.iter().any(|t| t.cat_id == cat_id))
}

const RVA_ADD_CATEGORY: usize = 0x023A_5790;
const RVA_FIND_OR_CREATE_SECTION: usize = 0x0239_E120;
const RVA_VEC_GROW: usize = 0x022B_E480;
const RVA_SORT_AND_COUNT_SECTIONS: usize = 0x0239_E0A0;
const RVA_SET_ROW_COUNT: usize = 0x0230_F020;
const RVA_SET_VISIBLE_ITEM_COUNT: usize = 0x05A0_ECA0;
const RVA_PUSH_BOOL: usize = 0x0239_EEE0;
const RVA_PUSH_I32: usize = 0x023A_38E0;
const RVA_TOGGLE_SYNC_BASE: usize = 0x0239_EEC0;
const RVA_SET_BOOL_FIELD: usize = 0x022D_A9F0;
const RVA_REFRESH_DESCRIPTION: usize = 0x0239_B480;

// Verified vtable method RVAs for base CSettingUIItem, Slider (`0x061C_ACA0`), and Toggle (`0x061C_5F50`).
const RVA_SLIDER_GET_IFACE: usize = 0x023A_34A0;
const RVA_SLIDER_GET_DESC: usize = 0x0238_1C20;
const RVA_SLIDER_ISA: usize = 0x023A_34D0;
const RVA_SLIDER_RTTI_20: usize = 0x023A_3510;
const RVA_SLIDER_RTTI_28: usize = 0x023A_3530;
const RVA_SLIDER_RTTI_30: usize = 0x022F_BBA0;
const RVA_TOGGLE_GET_IFACE: usize = 0x0239_F880;
const RVA_TOGGLE_GET_DESC: usize = 0x0238_1F50;
const RVA_BASE_ISA: usize = 0x0239_EE10;
const RVA_BASE_RTTI_20: usize = 0x0239_EE40;
const RVA_BASE_RTTI_28: usize = 0x0018_AB70;
const RVA_BASE_RTTI_30: usize = 0x0224_D620;
const RVA_NOOP_RET: usize = 0x0000_4380;
const RVA_RET_ZERO: usize = 0x0000_4810;

// vtable1 (`0x061c5df0`) slots +0x08..+0x20.
const RVA_VT1_GET_LABEL: usize = 0x0239_ECA0;
const RVA_VT1_SLOT2: usize = 0x0042_6320;
const RVA_VT1_SLOT3: usize = 0x0001_CEF0;
const RVA_VT1_SLOT4: usize = 0x0239_ECB0;

// vtable2 (`0x061c5e20`) slots +0x08..+0x40.
const RVA_VT2_GET_DESC: usize = 0x0239_EB80;
const RVA_VT2_SLOT2: usize = 0x0222_1120;
const RVA_VT2_GET_SUBDESC: usize = 0x0239_EB90;

// Stock icon & widget type hashes verified from disassembly (`the tab-filling function`).
const WIDGET_SLIDER_INT: u32 = 0x80F3_187A;
const WIDGET_CHOICE: u32 = 0xE870_16BD;
const WIDGET_BUTTON: u32 = 0xB45C_2D5A;
const BUTTON_TRANSITION: u64 = 0xC6AD_0FFE;
const RVA_BUTTON_GET_IFACE: usize = 0x0239_EF20;
const RVA_BUTTON_GET_DESC: usize = 0x0239_FB50;
const RESET: u32 = 1;
const EXACT: u32 = 2;
const CHILD: u32 = 4;
const FOCUS: u32 = 8;
const RECORDING: u32 = 16;
const TYPING: u32 = 32;
const RESET_ALL: u32 = 64;
const PAD_CAPTURE: u32 = 256;
fn can_reset(ix: usize) -> u8 {
    u8::from(
        screen_lock()
            .as_ref()
            .and_then(|s| s.rows.get(ix))
            .is_some_and(|r| r.flags & RESET != 0 && r.visibility == ENABLED),
    )
}
const WIDGET_TOGGLE_BOOL: u32 = 0x21FD_55A2;
const TOGGLE_BINDING_TAG: u32 = 0x471B_54F1;

// the UI renderer binding field hashes (verified from CSettingUIItem & Slider parStructure tables).
const HASH_LABEL: u32 = 0xACEC_22BE; // "Name" (+0x1C)
const HASH_DESC: u32 = 0x2A6B_6DFE; // "Description" (+0x20)
const HASH_IS_ENABLED: u32 = 0x769B_5CD3; // "Enabled" (+0x39)
const HASH_CAN_RESTORE: u32 = 0x654F_7DF1; // (+0x3A)
const HASH_SLIDER_VALUE: u32 = 0xF4E5_3011; // "Value" (+0x68)
const HASH_SLIDER_MAX: u32 = 0x2463_6400; // (+0x70)
const HASH_SLIDER_VAL_MINUS_MIN: u32 = 0x3DBC_F2F4; // (+0x78)
const HASH_SLIDER_MAX_MINUS_MIN: u32 = 0x3790_F4F2; // (+0x7C)

// Custom GXT hash namespace (`0xC6AD_0000..=0xC6AD_0FFF`).
// Bit 11 (`0x0800`) is the generation toggle bit: flipping it forces the UI renderer to re-fetch the
// freshly updated string for the same underlying slot (`hash & 0x07FF`).
const TEXT_SLOTS: usize = 1050;
const TEXT_RINGS: usize = 4;
const TEXT_CAP: usize = 2560;

struct TextSlot {
    active: AtomicU8,
    bufs: UnsafeCell<[[u8; TEXT_CAP]; TEXT_RINGS]>,
}

impl TextSlot {
    fn new() -> Self {
        Self {
            active: AtomicU8::new(0),
            bufs: UnsafeCell::new([[0u8; TEXT_CAP]; TEXT_RINGS]),
        }
    }
}

struct TextTable {
    slots: Box<[TextSlot]>,
    write_lock: Mutex<()>,
}

// SAFETY: Readers read only `bufs[active]` via `UnsafeCell::get()` after Acquire load; writers
// serialize via `write_lock` and write exclusively into `bufs[(active + 1) % TEXT_RINGS]`
// before Release store.
unsafe impl Sync for TextTable {}

static TEXTS: OnceLock<&'static TextTable> = OnceLock::new();

fn texts() -> &'static TextTable {
    *TEXTS.get_or_init(|| {
        let mut v = Vec::with_capacity(TEXT_SLOTS);
        for _ in 0..TEXT_SLOTS {
            v.push(TextSlot::new());
        }
        Box::leak(Box::new(TextTable {
            slots: v.into_boxed_slice(),
            write_lock: Mutex::new(()),
        }))
    })
}

fn set_text(hash_or_slot: u32, text: &str) {
    let slot_idx = (hash_or_slot & HASH_SLOT_MASK) as usize;
    let tbl = texts();
    let Some(slot) = tbl.slots.get(slot_idx) else {
        return;
    };
    let _guard = tbl.write_lock.lock().unwrap_or_else(|e| e.into_inner());
    let cur = usize::from(slot.active.load(Ordering::Relaxed)) % TEXT_RINGS;
    let next = (cur + 1) % TEXT_RINGS;
    // Truncate cleanly on a UTF-8 character boundary to fit TEXT_CAP - 1 bytes + NUL.
    let mut end = text.len().min(TEXT_CAP - 1);
    while end > 0 && !text.is_char_boundary(end) {
        end -= 1;
    }
    // Reuse stable strings: a single slider movement should not churn every
    // label buffer, including those the game is still displaying.
    let active = unsafe {
        slot.bufs
            .get()
            .cast::<[u8; TEXT_CAP]>()
            .add(cur)
            .cast::<c_char>()
    };
    if unsafe { std::ffi::CStr::from_ptr(active) }.to_bytes() == &text.as_bytes()[..end] {
        return;
    }
    // SAFETY: `write_lock` guarantees exclusive writer access to inactive ring slot `next`.
    // Pointer arithmetic avoids creating any `&mut`/`&` reference to the outer 4-ring array.
    unsafe {
        let dst = slot
            .bufs
            .get()
            .cast::<[u8; TEXT_CAP]>()
            .add(next)
            .cast::<u8>();
        std::ptr::copy_nonoverlapping(text.as_ptr(), dst, end);
        dst.add(end).write(0);
    }
    slot.active.store(next as u8, Ordering::Release);
}

fn get_text(hash: u32) -> *const c_char {
    if let Some(static_ptr) = static_text(hash) {
        return static_ptr;
    }
    let slot_idx = (hash & HASH_SLOT_MASK) as usize;
    let tbl = texts();
    let Some(slot) = tbl.slots.get(slot_idx) else {
        return c"".as_ptr();
    };
    let cur = usize::from(slot.active.load(Ordering::Acquire)) % TEXT_RINGS;
    // SAFETY: `bufs[cur]` was fully written + NUL-terminated before Release store to `active`,
    // and the table is leaked for `'static`. Uses raw pointer arithmetic so no outer-array ref is formed.
    unsafe {
        slot.bufs
            .get()
            .cast::<[u8; TEXT_CAP]>()
            .add(cur)
            .cast::<c_char>()
    }
}
// Exact Engine Struct Layouts (`settings screen` Sections & `CSettingUIItem`)
// ============================================================================

#[repr(C)]
struct SectionInfo {
    header_gxt_hash: u32,
    sort_order: u32,
}

#[repr(C)]
struct Section {
    cap: u32,
    count: u32,
    items: *mut *mut c_void,
    header_hash: u32,
    sort_order: u32,
    has_visible: u8,
    _pad: [u8; 7],
}

#[repr(C)]
struct NativeSliderItem {
    vtable0: *const [usize; 10],
    vtable1: *const [usize; 5],
    vtable2: *const [usize; 9],
    sort_order: u32,
    label_hash: u32,
    desc_hash: u32,
    disabled_reason_hash: u32,
    pad_28: u32,
    extra_hash: u32,
    sub_desc_hash: u32,
    widget_type: u32,
    vis_state: u8,
    is_enabled: u8,
    can_restore: u8,
    _pad3b: [u8; 5],
    // Kept zeroed to match stock slider class `0x061C_ACA0` (whose `+0x58 == 0`).
    _reserved40: [u8; 0x20],
    iface_vtable: *const [usize; 2],
    value: i32,
    min: i32,
    max: i32,
    step: i32,
    value_minus_min: i32,
    max_minus_min: i32,
    // Trailing Rust-owned metadata (strictly past the engine's 0x80-byte slider object).
    kind: u32,
    param: u32,
    last_gen: u32,
    env_locked: u8,
    _pad_end: [u8; 3],
}

#[repr(C)]
union ToggleOrLink {
    iface_vtable: *const [usize; 2],
    transition: u64,
}
#[repr(C)]
struct NativeToggleItem {
    vtable0: *const [usize; 10],
    vtable1: *const [usize; 5],
    vtable2: *const [usize; 9],
    sort_order: u32,
    label_hash: u32,
    desc_hash: u32,
    disabled_reason_hash: u32,
    pad_28: u32,
    extra_hash: u32,
    sub_desc_hash: u32,
    widget_type: u32,
    vis_state: u8,
    is_enabled: u8,
    can_restore: u8,
    _pad3b: [u8; 5],
    flags_40: [u8; 8],
    binding: ToggleOrLink,
    toggle_tag: u32,
    bool_value: u8,
    _pad55: [u8; 3],
    // Trailing Rust-owned metadata (strictly past the engine's 0x58-byte toggle object).
    kind: u32,
    param: u32,
    last_gen: u32,
    env_locked: u8,
    _pad_end: [u8; 3],
}

// Compile-time verification that every single struct offset matches the supported executable.
const _: () = {
    assert!(std::mem::size_of::<SectionInfo>() == 0x08);
    assert!(std::mem::size_of::<Section>() == 0x20);
    assert!(offset_of!(Section, count) == 0x04);
    assert!(offset_of!(Section, items) == 0x08);
    assert!(offset_of!(Section, header_hash) == 0x10);
    assert!(offset_of!(Section, has_visible) == 0x18);

    assert!(offset_of!(NativeSliderItem, vtable0) == 0x00);
    assert!(offset_of!(NativeSliderItem, vtable1) == 0x08);
    assert!(offset_of!(NativeSliderItem, vtable2) == 0x10);
    assert!(offset_of!(NativeSliderItem, sort_order) == 0x18);
    assert!(offset_of!(NativeSliderItem, label_hash) == 0x1C);
    assert!(offset_of!(NativeSliderItem, desc_hash) == 0x20);
    assert!(offset_of!(NativeSliderItem, disabled_reason_hash) == 0x24);
    assert!(offset_of!(NativeSliderItem, sub_desc_hash) == 0x30);
    assert!(offset_of!(NativeSliderItem, widget_type) == 0x34);
    assert!(offset_of!(NativeSliderItem, vis_state) == 0x38);
    assert!(offset_of!(NativeSliderItem, is_enabled) == 0x39);
    assert!(offset_of!(NativeSliderItem, can_restore) == 0x3A);
    assert!(offset_of!(NativeSliderItem, iface_vtable) == 0x60);
    assert!(offset_of!(NativeSliderItem, value) == 0x68);
    assert!(offset_of!(NativeSliderItem, min) == 0x6C);
    assert!(offset_of!(NativeSliderItem, max) == 0x70);
    assert!(offset_of!(NativeSliderItem, step) == 0x74);
    assert!(offset_of!(NativeSliderItem, value_minus_min) == 0x78);
    assert!(offset_of!(NativeSliderItem, max_minus_min) == 0x7C);
    assert!(offset_of!(NativeSliderItem, kind) == 0x80);

    assert!(offset_of!(NativeToggleItem, vtable0) == 0x00);
    assert!(offset_of!(NativeToggleItem, vtable1) == 0x08);
    assert!(offset_of!(NativeToggleItem, vtable2) == 0x10);
    assert!(offset_of!(NativeToggleItem, sort_order) == 0x18);
    assert!(offset_of!(NativeToggleItem, label_hash) == 0x1C);
    assert!(offset_of!(NativeToggleItem, desc_hash) == 0x20);
    assert!(offset_of!(NativeToggleItem, widget_type) == 0x34);
    assert!(offset_of!(NativeToggleItem, vis_state) == 0x38);
    assert!(offset_of!(NativeToggleItem, is_enabled) == 0x39);
    assert!(offset_of!(NativeToggleItem, can_restore) == 0x3A);
    assert!(offset_of!(NativeToggleItem, binding) == 0x48);
    assert!(offset_of!(NativeToggleItem, toggle_tag) == 0x50);
    assert!(offset_of!(NativeToggleItem, bool_value) == 0x54);
    assert!(offset_of!(NativeToggleItem, kind) == 0x58);
};

// ============================================================================
// Runtime-Initialized Custom Vtables (Rust-Owned Deleting Destructors)
// ============================================================================

struct Vtables {
    slider_vt0: [usize; 10],
    slider_vt1: [usize; 5],
    slider_vt2: [usize; 9],
    slider_iface: [usize; 2],
    toggle_vt0: [usize; 10],
    button_vt0: [usize; 10],
    toggle_vt1: [usize; 5],
    toggle_vt2: [usize; 9],
    toggle_iface: [usize; 2],
}

static VTABLES: OnceLock<Vtables> = OnceLock::new();

fn build_vtables(base: usize) -> Vtables {
    Vtables {
        slider_vt0: [
            slider_dtor as *const () as usize,
            base + RVA_SLIDER_GET_IFACE,
            base + RVA_SLIDER_GET_DESC,
            base + RVA_SLIDER_ISA,
            base + RVA_SLIDER_RTTI_20,
            base + RVA_SLIDER_RTTI_28,
            base + RVA_SLIDER_RTTI_30,
            slider_init as *const () as usize,
            slider_vis as *const () as usize,
            slider_sync as *const () as usize,
        ],
        slider_vt1: [
            slider_dtor_adj8 as *const () as usize,
            base + RVA_VT1_GET_LABEL,
            base + RVA_VT1_SLOT2,
            base + RVA_VT1_SLOT3,
            base + RVA_VT1_SLOT4,
        ],
        slider_vt2: [
            slider_dtor_adj16 as *const () as usize,
            base + RVA_VT2_GET_DESC,
            base + RVA_VT2_SLOT2,
            base + RVA_VT2_GET_SUBDESC,
            base + RVA_VT2_SLOT2,
            base + RVA_RET_ZERO,
            base + RVA_NOOP_RET,
            base + RVA_RET_ZERO,
            base + RVA_NOOP_RET,
        ],
        slider_iface: [
            slider_dtor_adj96 as *const () as usize,
            slider_on_apply as *const () as usize,
        ],
        // Button uses the base interfaces, not the toggle callback at +0x48.
        button_vt0: [
            toggle_dtor as *const () as usize,
            base + RVA_BUTTON_GET_IFACE,
            base + RVA_BUTTON_GET_DESC,
            base + RVA_BASE_ISA,
            base + RVA_BASE_RTTI_20,
            base + RVA_BASE_RTTI_28,
            base + RVA_BASE_RTTI_30,
            base + RVA_NOOP_RET,
            toggle_vis as *const () as usize,
            toggle_sync as *const () as usize,
        ],
        toggle_vt0: [
            toggle_dtor as *const () as usize,
            base + RVA_TOGGLE_GET_IFACE,
            base + RVA_TOGGLE_GET_DESC,
            base + RVA_BASE_ISA,
            base + RVA_BASE_RTTI_20,
            base + RVA_BASE_RTTI_28,
            base + RVA_BASE_RTTI_30,
            base + RVA_NOOP_RET,
            toggle_vis as *const () as usize,
            toggle_sync as *const () as usize,
        ],
        toggle_vt1: [
            toggle_dtor_adj8 as *const () as usize,
            base + RVA_VT1_GET_LABEL,
            base + RVA_VT1_SLOT2,
            base + RVA_VT1_SLOT3,
            base + RVA_VT1_SLOT4,
        ],
        toggle_vt2: [
            toggle_dtor_adj16 as *const () as usize,
            base + RVA_VT2_GET_DESC,
            base + RVA_VT2_SLOT2,
            base + RVA_VT2_GET_SUBDESC,
            base + RVA_VT2_SLOT2,
            base + RVA_RET_ZERO,
            base + RVA_NOOP_RET,
            base + RVA_RET_ZERO,
            base + RVA_NOOP_RET,
        ],
        toggle_iface: [
            toggle_dtor_adj72 as *const () as usize,
            toggle_on_change as *const () as usize,
        ],
    }
}

// ============================================================================
// Custom Slider Virtual Methods
// ============================================================================

unsafe extern "system" fn slider_dtor(this: *mut NativeSliderItem, flags: u32) -> *mut c_void {
    if !this.is_null() && (flags & 1) != 0 {
        unsafe { drop(Box::from_raw(this)) };
    }
    this.cast()
}

unsafe extern "system" fn slider_dtor_adj8(sub: *mut c_void, flags: u32) -> *mut c_void {
    if sub.is_null() {
        return std::ptr::null_mut();
    }
    let this = unsafe { sub.cast::<u8>().sub(0x08).cast::<NativeSliderItem>() };
    unsafe { slider_dtor(this, flags) }
}

unsafe extern "system" fn slider_dtor_adj16(sub: *mut c_void, flags: u32) -> *mut c_void {
    if sub.is_null() {
        return std::ptr::null_mut();
    }
    let this = unsafe { sub.cast::<u8>().sub(0x10).cast::<NativeSliderItem>() };
    unsafe { slider_dtor(this, flags) }
}

unsafe extern "system" fn slider_dtor_adj96(sub: *mut c_void, flags: u32) -> *mut c_void {
    if sub.is_null() {
        return std::ptr::null_mut();
    }
    let this = unsafe { sub.cast::<u8>().sub(0x60).cast::<NativeSliderItem>() };
    unsafe { slider_dtor(this, flags) }
}

unsafe extern "system" fn slider_init(this: *mut NativeSliderItem) {
    if this.is_null() {
        return;
    }
    unsafe {
        let min = (*this).min;
        let max = (*this).max;
        let val = (min + row_current((*this).param as usize)).clamp(min, max);
        (*this).value = val;
        (*this).value_minus_min = val - min;
        (*this).max_minus_min = (max - min).max(1);
        (*this).is_enabled = u8::from((*this).env_locked == 0);
        (*this).can_restore = can_reset((*this).param as usize);
    }
}

unsafe fn sync_text_hashes(
    base: usize,
    last_gen: *mut u32,
    label_hash: *mut u32,
    desc_hash: *mut u32,
    binding_path: *mut c_void,
) -> bool {
    let cur_gen = UI_GEN.load(Ordering::Acquire);
    unsafe {
        if *last_gen == cur_gen {
            return false;
        }
        *last_gen = cur_gen;
        let new_label = (*label_hash) ^ HASH_GEN_BIT;
        let new_desc = (*desc_hash) ^ HASH_GEN_BIT;
        if !binding_path.is_null() {
            type PushU32 = unsafe extern "system" fn(*mut u32, u32, *mut c_void, u32);
            let push_u32: PushU32 = std::mem::transmute(base + RVA_PUSH_I32);
            push_u32(label_hash, new_label, binding_path, HASH_LABEL);
            push_u32(desc_hash, new_desc, binding_path, HASH_DESC);
        }
        // Fallback if the UI binding manager is not active yet.
        if *label_hash != new_label {
            *label_hash = new_label;
        }
        if *desc_hash != new_desc {
            *desc_hash = new_desc;
        }
    }
    true
}

/// Pushes an `i32` binding property; when `force` is true, nudges `*field` first if it already
/// equals `desired` so `0x140388560` still notifies `g_binding_mgr` (needed because the widget's
/// reflection setter writes `(*this).value` before `OnApply` without notifying the UI binding).
unsafe fn push_i32_notifying(
    push_i32: unsafe extern "system" fn(*mut i32, i32, *mut c_void, u32),
    field: *mut i32,
    desired: i32,
    binding_path: *mut c_void,
    hash: u32,
    force: bool,
) {
    unsafe {
        if force && *field == desired {
            *field = desired.wrapping_sub(1);
        }
        push_i32(field, desired, binding_path, hash);
        if *field != desired {
            *field = desired;
        }
    }
}

unsafe extern "system" fn slider_vis(this: *mut NativeSliderItem) -> u8 {
    if this.is_null() {
        return 0;
    }
    unsafe {
        let state = row_visibility((*this).param as usize);
        (*this).env_locked = u8::from(state != ENABLED);
        (*this).vis_state = state;
        // The native refresh sums these returns to get the visible item count.
        u8::from(state != HIDDEN)
    }
}

unsafe extern "system" fn slider_sync(this: *mut NativeSliderItem, binding_path: *mut c_void) {
    if this.is_null() {
        return;
    }
    let base = IMAGE_BASE.load(Ordering::Acquire);
    if base == 0 {
        return;
    }

    type PushBool = unsafe extern "system" fn(*mut u8, u8, *mut c_void, u32);
    type PushI32 = unsafe extern "system" fn(*mut i32, i32, *mut c_void, u32);
    let push_bool: PushBool = unsafe { std::mem::transmute(base + RVA_PUSH_BOOL) };
    let push_i32: PushI32 = unsafe { std::mem::transmute(base + RVA_PUSH_I32) };

    unsafe {
        let gen_changed = sync_text_hashes(
            base,
            std::ptr::addr_of_mut!((*this).last_gen),
            std::ptr::addr_of_mut!((*this).label_hash),
            std::ptr::addr_of_mut!((*this).desc_hash),
            binding_path,
        );

        let min = (*this).min;
        let max = min + row_max((*this).param as usize);
        let val = (min + row_current((*this).param as usize)).clamp(min, max);
        let enabled = u8::from((*this).vis_state == ENABLED);
        let modified = can_reset((*this).param as usize);

        push_bool(
            std::ptr::addr_of_mut!((*this).can_restore),
            modified,
            binding_path,
            HASH_CAN_RESTORE,
        );
        push_bool(
            std::ptr::addr_of_mut!((*this).is_enabled),
            enabled,
            binding_path,
            HASH_IS_ENABLED,
        );
        push_i32(
            std::ptr::addr_of_mut!((*this).max),
            max,
            binding_path,
            HASH_SLIDER_MAX,
        );
        push_i32_notifying(
            push_i32,
            std::ptr::addr_of_mut!((*this).value),
            val,
            binding_path,
            HASH_SLIDER_VALUE,
            gen_changed,
        );
        push_i32_notifying(
            push_i32,
            std::ptr::addr_of_mut!((*this).value_minus_min),
            val - min,
            binding_path,
            HASH_SLIDER_VAL_MINUS_MIN,
            gen_changed,
        );
        push_i32(
            std::ptr::addr_of_mut!((*this).max_minus_min),
            (max - min).max(1),
            binding_path,
            HASH_SLIDER_MAX_MINUS_MIN,
        );
    }
}

unsafe extern "system" fn slider_on_apply(iface_ptr: *mut c_void) {
    if iface_ptr.is_null() {
        return;
    }
    unsafe {
        let this = iface_ptr.cast::<u8>().sub(0x60).cast::<NativeSliderItem>();
        if (*this).env_locked != 0 || (*this).kind != KIND_ROW {
            return;
        }
        let min = (*this).min;
        let max = (*this).max;
        let val = (*this).value.clamp(min, max);
        // Do not overwrite `value_minus_min` here (matches stock `0x1423a4ad0`): `slider_sync`
        // pushes both `HASH_SLIDER_VALUE` and `HASH_SLIDER_VAL_MINUS_MIN` through `g_binding_mgr`.
        row_set((*this).param as usize, val - min);
    }
}

// ============================================================================
// Custom Toggle / Keybind / Action Virtual Methods
// ============================================================================

unsafe extern "system" fn toggle_dtor(this: *mut NativeToggleItem, flags: u32) -> *mut c_void {
    if !this.is_null() && (flags & 1) != 0 {
        unsafe { drop(Box::from_raw(this)) };
    }
    this.cast()
}

unsafe extern "system" fn toggle_dtor_adj8(sub: *mut c_void, flags: u32) -> *mut c_void {
    if sub.is_null() {
        return std::ptr::null_mut();
    }
    let this = unsafe { sub.cast::<u8>().sub(0x08).cast::<NativeToggleItem>() };
    unsafe { toggle_dtor(this, flags) }
}

unsafe extern "system" fn toggle_dtor_adj16(sub: *mut c_void, flags: u32) -> *mut c_void {
    if sub.is_null() {
        return std::ptr::null_mut();
    }
    let this = unsafe { sub.cast::<u8>().sub(0x10).cast::<NativeToggleItem>() };
    unsafe { toggle_dtor(this, flags) }
}

unsafe extern "system" fn toggle_dtor_adj72(sub: *mut c_void, flags: u32) -> *mut c_void {
    if sub.is_null() {
        return std::ptr::null_mut();
    }
    let this = unsafe { sub.cast::<u8>().sub(0x48).cast::<NativeToggleItem>() };
    unsafe { toggle_dtor(this, flags) }
}

unsafe extern "system" fn toggle_vis(this: *mut NativeToggleItem) -> u8 {
    if this.is_null() {
        return 0;
    }
    unsafe {
        let state = row_visibility((*this).param as usize);
        (*this).env_locked = u8::from(state != ENABLED);
        (*this).vis_state = state;
        // The native refresh sums these returns to get the visible item count.
        u8::from(state != HIDDEN)
    }
}

unsafe fn set_toggle_bool_notifying(this: *mut NativeToggleItem, desired: u8) {
    unsafe {
        if (*this).bool_value == desired {
            return;
        }
        let base = IMAGE_BASE.load(Ordering::Acquire);
        if base == 0 {
            (*this).bool_value = desired;
            return;
        }
        type SetBoolField = unsafe extern "system" fn(*mut u8, u8, u32);
        let set_bool: SetBoolField = std::mem::transmute(base + RVA_SET_BOOL_FIELD);
        // Guard against re-entrant `OnChange` dispatch when syncing programmatically.
        let prev = SUPPRESS_TOGGLE_CALLBACK.swap(true, Ordering::AcqRel);
        set_bool(std::ptr::addr_of_mut!((*this).bool_value), desired, 0);
        SUPPRESS_TOGGLE_CALLBACK.store(prev, Ordering::Release);
    }
}

unsafe extern "system" fn toggle_sync(this: *mut NativeToggleItem, binding_path: *mut c_void) {
    if this.is_null() {
        return;
    }
    let base = IMAGE_BASE.load(Ordering::Acquire);
    if base == 0 {
        return;
    }

    type ToggleSyncBase = unsafe extern "system" fn(*mut NativeToggleItem, *mut c_void);
    type PushBool = unsafe extern "system" fn(*mut u8, u8, *mut c_void, u32);
    let sync_base: ToggleSyncBase = unsafe { std::mem::transmute(base + RVA_TOGGLE_SYNC_BASE) };
    let push_bool: PushBool = unsafe { std::mem::transmute(base + RVA_PUSH_BOOL) };

    unsafe {
        sync_text_hashes(
            base,
            std::ptr::addr_of_mut!((*this).last_gen),
            std::ptr::addr_of_mut!((*this).label_hash),
            std::ptr::addr_of_mut!((*this).desc_hash),
            binding_path,
        );

        if (*this).widget_type == WIDGET_TOGGLE_BOOL {
            let desired_bool = u8::from(row_current((*this).param as usize) != 0);
            set_toggle_bool_notifying(this, desired_bool);
        }

        sync_base(this, binding_path);
        push_bool(
            std::ptr::addr_of_mut!((*this).can_restore),
            can_reset((*this).param as usize),
            binding_path,
            HASH_CAN_RESTORE,
        );
    }
}

unsafe extern "system" fn toggle_on_change(
    iface_ptr: *mut c_void,
    _rdx: usize,
    _r8: usize,
    field_ptr: *mut c_void,
) {
    if iface_ptr.is_null() || SUPPRESS_TOGGLE_CALLBACK.load(Ordering::Acquire) {
        return;
    }
    let expected_field = unsafe { iface_ptr.cast::<u8>().add(0x0C).cast::<c_void>() };
    if field_ptr != expected_field {
        return;
    }
    unsafe {
        let this = iface_ptr.cast::<u8>().sub(0x48).cast::<NativeToggleItem>();
        if (*this).env_locked != 0 {
            return;
        }
        let new_val = (*this).bool_value != 0;
        let kind = (*this).kind;
        let param = (*this).param as usize;
        if kind == KIND_ROW {
            row_set(param, i32::from(new_val));
        }
    }
}

// ============================================================================
// Item & Section Builders (Called Inside `row filling`)
// ============================================================================

fn alloc_slider(
    vt: &'static Vtables,
    sort_order: u32,
    row_ix: usize,
    choice_count: usize,
    label_hash: u32,
    desc_hash: u32,
    env_locked: bool,
) -> *mut c_void {
    let max_val = choice_count.saturating_sub(1).min(i32::MAX as usize) as i32;
    let val = row_current(row_ix).clamp(0, max_val);
    let item = Box::new(NativeSliderItem {
        vtable0: &vt.slider_vt0,
        vtable1: &vt.slider_vt1,
        vtable2: &vt.slider_vt2,
        sort_order,
        label_hash,
        desc_hash,
        disabled_reason_hash: 0,
        pad_28: 0,
        extra_hash: 0,
        sub_desc_hash: 0,
        widget_type: WIDGET_SLIDER_INT,
        vis_state: u8::from(env_locked),
        is_enabled: u8::from(!env_locked),
        can_restore: 0,
        _pad3b: [0; 5],
        _reserved40: [0; 0x20],
        iface_vtable: &vt.slider_iface,
        value: val,
        min: 0,
        max: max_val,
        step: 1,
        value_minus_min: val,
        max_minus_min: max_val.max(1),
        kind: KIND_ROW,
        param: row_ix as u32,
        last_gen: UI_GEN.load(Ordering::Acquire),
        env_locked: u8::from(env_locked),
        _pad_end: [0; 3],
    });
    Box::into_raw(item).cast()
}

fn alloc_toggle(
    vt: &'static Vtables,
    sort_order: u32,
    label_hash: u32,
    desc_hash: u32,
    initial_bool: bool,
    kind: u32,
    param: u32,
    env_locked: bool,
) -> *mut c_void {
    let item = Box::new(NativeToggleItem {
        vtable0: &vt.toggle_vt0,
        vtable1: &vt.toggle_vt1,
        vtable2: &vt.toggle_vt2,
        sort_order,
        label_hash,
        desc_hash,
        disabled_reason_hash: 0,
        pad_28: 0,
        extra_hash: 0,
        sub_desc_hash: 0,
        widget_type: WIDGET_TOGGLE_BOOL,
        vis_state: u8::from(env_locked),
        is_enabled: u8::from(!env_locked),
        can_restore: 0,
        _pad3b: [0; 5],
        flags_40: [0; 8],
        binding: ToggleOrLink {
            iface_vtable: &vt.toggle_iface,
        },
        toggle_tag: TOGGLE_BINDING_TAG,
        bool_value: u8::from(initial_bool),
        _pad55: [0; 3],
        kind,
        param,
        last_gen: UI_GEN.load(Ordering::Acquire),
        env_locked: u8::from(env_locked),
        _pad_end: [0; 3],
    });
    Box::into_raw(item).cast()
}

fn make_widget(
    vt: &'static Vtables,
    order: u32,
    ix: usize,
    kind: u32,
    count: usize,
    enabled: bool,
    label: u32,
    desc: u32,
) -> *mut c_void {
    let reset = can_reset(ix);
    if kind == 0 || kind == 2 {
        let ptr = alloc_toggle(
            vt,
            order,
            label,
            desc,
            row_current(ix) != 0,
            KIND_ROW,
            ix as u32,
            !enabled,
        );
        // The link descriptor reads a 32-bit Transition in place of the toggle interface.
        // Its private key is consumed only by the active radio page.
        let item = unsafe { &mut *ptr.cast::<NativeToggleItem>() };
        item.can_restore = reset;
        if kind == 2 {
            item.vtable0 = &vt.button_vt0;
            item.widget_type = WIDGET_BUTTON;
            item.binding = ToggleOrLink {
                transition: BUTTON_TRANSITION,
            };
            item.toggle_tag = 0;
        }
        ptr
    } else {
        let ptr = alloc_slider(vt, order, ix, count, label, desc, !enabled);
        let item = unsafe { &mut *ptr.cast::<NativeSliderItem>() };
        item.can_restore = reset;
        if kind == 3 {
            item.widget_type = WIDGET_CHOICE;
        } else if let Some((minimum, step)) = screen_lock()
            .as_ref()
            .and_then(|s| s.rows.get(ix))
            .map(|r| (r.minimum, r.step))
        {
            // The native label is bound to Value, not ValueMinusMin.
            // Signed audio is already a percentage here. Positive minima retain units.
            item.min = minimum;
            item.max += minimum;
            item.value += minimum;
            item.step = step;
        }
        ptr
    }
}

unsafe fn push_item_to_section(base: usize, section: *mut Section, item: *mut c_void) {
    if section.is_null() || item.is_null() {
        return;
    }
    type VecGrow = unsafe extern "system" fn(*mut Section, u32);
    type InitFn = unsafe extern "system" fn(*mut c_void);
    type VisFn = unsafe extern "system" fn(*mut c_void) -> u8;

    // Use raw pointer reads/writes across `grow(section, new_cap)` so LLVM never assumes
    // `noalias` over `section` while C++ reallocates `section->items` and updates `section->cap`.
    unsafe {
        let count = (*section).count;
        let cap = (*section).cap;
        if count == cap {
            let new_cap = if cap == 0 { 8 } else { cap.saturating_mul(2) };
            let grow: VecGrow = std::mem::transmute(base + RVA_VEC_GROW);
            grow(section, new_cap);
        }
        let items = (*section).items;
        let cur_count = (*section).count;
        let cur_cap = (*section).cap;
        if items.is_null() || cur_count >= cur_cap {
            // Grow failed; destroy the Rust-allocated item immediately so it does not leak.
            let vt0 = *(item as *const *const usize);
            let dtor: unsafe extern "system" fn(*mut c_void, u32) -> *mut c_void =
                std::mem::transmute(*vt0);
            dtor(item, 1);
            return;
        }

        // Call virtual Init (+0x38) and UpdateVisibility (+0x40) matching the engine's own loop.
        let vt0 = *(item as *const *const usize);
        let init_fn: InitFn = std::mem::transmute(*vt0.add(7));
        let vis_fn: VisFn = std::mem::transmute(*vt0.add(8));
        init_fn(item);
        let _ = vis_fn(item);
        items.add(cur_count as usize).write(item);
        (*section).count = cur_count + 1;
    }
}

// ============================================================================
// Detour Handlers (`the text lookup`, `tab filling`, `row filling`, `screen update`)
// ============================================================================

// ---------------------------------------------------------------- the Settings screen's hooks

/// `the tab-filling function`: the title's own tabs unless the launch asked for ours.
pub(crate) unsafe extern "system" fn hook_fill_tabs(this: *mut c_void) {
    type Orig = unsafe extern "system" fn(*mut c_void);
    let orig: Orig = unsafe { std::mem::transmute(ORIG_FILL_TABS.load(Ordering::Acquire)) };
    let base = IMAGE_BASE.load(Ordering::Acquire);
    let pending = take_pending();
    let same_menu = !this.is_null()
        && ACTIVE_SCREEN.load(Ordering::Acquire) != SCREEN_NONE
        && ACTIVE_MENU.load(Ordering::Acquire) == this as usize;
    let kind = if base == 0 || this.is_null() {
        SCREEN_NONE
    } else if pending != SCREEN_NONE && claim_page() {
        pending
    } else if same_menu {
        ACTIVE_SCREEN.load(Ordering::Acquire)
    } else {
        SCREEN_NONE
    };
    if kind == SCREEN_NONE {
        crate::pause_entries::cr_cancel_sidebar_return();
        if ACTIVE_SCREEN.swap(SCREEN_NONE, Ordering::AcqRel) == SCREEN_RADIO {
            crate::enqueue(2, 0, 0, 0);
            if crate::pause_entries::official() {
                release_page();
            }
            *screen_lock() = None;
        }
        CATEGORY.store(0, Ordering::Release);
        ACTIVE_MENU.store(0, Ordering::Release);
        unsafe { orig(this) };
        return;
    }
    let screen = build(kind);
    if screen.tabs.is_empty() {
        if ACTIVE_SCREEN.swap(SCREEN_NONE, Ordering::AcqRel) == SCREEN_RADIO {
            crate::enqueue(2, 0, 0, 0);
            *screen_lock() = None;
        }
        if crate::pause_entries::official() {
            release_page();
        }
        unsafe { orig(this) };
        return;
    }
    if !same_menu {
        crate::enqueue(1, 0, 0, 0);
        crate::enqueue(5, 0, 0, 0);
        crate::log("opening Custom Radio Settings");
    }
    let cats: Vec<u32> = screen.tabs.iter().map(|t| t.cat_id).collect();
    *screen_lock() = Some(screen);
    ACTIVE_SCREEN.store(kind, Ordering::Release);
    ACTIVE_MENU.store(this as usize, Ordering::Release);
    DIRTY.store(true, Ordering::Release);

    // The stock category container reset + binding (`0x023A_5599..0x023A_55D0`), then our tabs.
    type ClearCategories = unsafe extern "system" fn(*mut c_void);
    type GetBindingCtx = unsafe extern "system" fn() -> *mut c_void;
    type BindCategories =
        unsafe extern "system" fn(*mut c_void, i32, *mut c_void, *mut c_void, *const u32);
    let clear_categories: ClearCategories =
        unsafe { std::mem::transmute(base + RVA_CLEAR_CATEGORIES) };
    let get_binding_ctx: GetBindingCtx = unsafe { std::mem::transmute(base + RVA_GET_BINDING_CTX) };
    let bind_categories: BindCategories =
        unsafe { std::mem::transmute(base + RVA_BIND_CATEGORIES) };
    let add_category: AddCategory = unsafe { std::mem::transmute(base + RVA_ADD_CATEGORY) };
    let binding_key = BINDING_CATEGORIES_KEY;
    unsafe {
        clear_categories((this as usize + 0xED8) as *mut c_void);
        let ctx = get_binding_ctx();
        bind_categories(
            (this as usize + 0x1B6C) as *mut c_void,
            -1,
            ctx,
            (this as usize + 0xE00) as *mut c_void,
            &binding_key,
        );
        add_radio_tabs(this, &cats, add_category);
    }
}

/// `the row-filling function`: our tab's rows as the title's own items.
pub(crate) unsafe extern "system" fn hook_fill_rows(
    page_model: *mut c_void,
    cat_id_ptr: *const u32,
) {
    unsafe {
        fill_page(page_model, cat_id_ptr, true);
    }
}
unsafe fn fill_page(page_model: *mut c_void, cat_id_ptr: *const u32, announce: bool) {
    type Orig = unsafe extern "system" fn(*mut c_void, *const u32);
    let orig: Orig = unsafe { std::mem::transmute(ORIG_FILL_ROWS.load(Ordering::Acquire)) };
    if page_model.is_null() || cat_id_ptr.is_null() {
        unsafe { orig(page_model, cat_id_ptr) };
        return;
    }
    let cat_id = unsafe { *cat_id_ptr };
    let base = IMAGE_BASE.load(Ordering::Acquire);
    let (Some(vt), true) = (VTABLES.get(), base != 0 && is_our_category(cat_id)) else {
        unsafe { orig(page_model, cat_id_ptr) };
        return;
    };
    if announce
        && let Some(i) = screen_lock()
            .as_ref()
            .and_then(|s| s.tabs.iter().position(|t| t.cat_id == cat_id))
    {
        CATEGORY.store(cat_id, Ordering::Release);
        LINEAR.store(0, Ordering::Release);
        DIRTY.store(true, Ordering::Release);
        crate::enqueue(5, i as u32, 0, 0);
    }
    // 1. The previous tab's sections and items go through the title's own `cat == 0` path.
    let zero_cat: u32 = 0;
    unsafe { orig(page_model, &zero_cat) };
    unsafe { ((page_model as usize + 0x22C) as *mut u32).write(cat_id) };

    type FindOrCreateSection =
        unsafe extern "system" fn(*mut c_void, *const SectionInfo) -> *mut Section;
    type SortAndCountSections = unsafe extern "system" fn(*mut c_void, *mut u32) -> u32;
    type SetRowCount = unsafe extern "system" fn(*mut c_void, u32);
    type SetVisibleItemCount = unsafe extern "system" fn(*mut c_void, u32, u32);
    let find_or_create: FindOrCreateSection =
        unsafe { std::mem::transmute(base + RVA_FIND_OR_CREATE_SECTION) };
    let sort_and_count: SortAndCountSections =
        unsafe { std::mem::transmute(base + RVA_SORT_AND_COUNT_SECTIONS) };
    let set_row_count: SetRowCount = unsafe { std::mem::transmute(base + RVA_SET_ROW_COUNT) };
    let set_visible_count: SetVisibleItemCount =
        unsafe { std::mem::transmute(base + RVA_SET_VISIBLE_ITEM_COUNT) };

    // 2. The tab's sections, in order, each with its rows (built from a copy: no lock held while
    //    the title runs our items' methods).
    let plan: Vec<(u32, Vec<(usize, u32, usize, bool, u32, u32)>)> = {
        let guard = screen_lock();
        let Some(s) = guard.as_ref() else { return };
        let Some(tab) = s.tabs.iter().find(|t| t.cat_id == cat_id) else {
            return;
        };
        tab.sections
            .iter()
            .map(|sec| {
                let rows = sec
                    .rows
                    .iter()
                    .map(|&ix| {
                        let r = &s.rows[ix];
                        (
                            ix,
                            r.kind,
                            r.count,
                            r.visibility == ENABLED,
                            r.label_slot,
                            r.desc_slot,
                        )
                    })
                    .collect();
                (sec.title_slot, rows)
            })
            .collect()
    };
    for (order, (title_slot, rows)) in plan.into_iter().enumerate() {
        let sec = unsafe {
            find_or_create(
                page_model,
                &SectionInfo {
                    header_gxt_hash: HASH_PREFIX | title_slot,
                    sort_order: priority(order),
                },
            )
        };
        for (n, (ix, kind, count, enabled, label_slot, desc_slot)) in rows.into_iter().enumerate() {
            let label = HASH_PREFIX | label_slot;
            let desc = HASH_PREFIX | desc_slot;
            let item = make_widget(vt, priority(n), ix, kind, count, enabled, label, desc);
            unsafe { push_item_to_section(base, sec, item) };
        }
    }

    // 3. Sections, rows and visible items as the title finishes its own tabs.
    let mut visible_items = 0u32;
    let total_rows = unsafe { sort_and_count(page_model, &mut visible_items) };
    if !announce {
        crate::log(&format!(
            "radio context changed: {visible_items} visible rows"
        ));
    }
    let row_count = if total_rows >= 2 {
        total_rows - 1
    } else {
        total_rows
    };
    unsafe {
        set_row_count(page_model, row_count);
        set_visible_count(
            (page_model as usize + 0x228) as *mut c_void,
            visible_items,
            0,
        );
    }
}

// Native Settings sends its commands through the same UI binding dispatcher as the
// other screens. Only consume our commands while a radio category is actually active.
pub(crate) const RVA_UI_COMMAND: usize = 0x022B_EE30;
pub(crate) const PROLOGUE_UI_COMMAND: &[u8] = &[
    0x56, 0x57, 0x53, 0x48, 0x83, 0xec, 0x30, 0x48, 0x89, 0xcf, 0x48, 0x89, 0xd6, 0x8b, 0x49, 0x1c,
];
pub(crate) static ORIG_UI_COMMAND: AtomicUsize = AtomicUsize::new(0);
static CATEGORY: AtomicU32 = AtomicU32::new(0);
static LINEAR: AtomicU32 = AtomicU32::new(0);
const FOCUSED_INDEX: u32 = 0x6083_0F9B;
const RESTORE_ALL_ENABLED: u32 = 0xB19A_2AFA;
const ACCEPT: u32 = 0x4557_A5DF;
const BACK: u32 = 0x7908_12E7;
const DEFAULT_ONE: u32 = 0x8E7C_F5A6;
const DEFAULT_ALL: u32 = 0xAD8A_4056;
const NAV_PAGE: u32 = 0x95f643;
const NAV_ALL: u32 = 0xc80b7bdc;
const NAV_SECONDARY: u32 = 0x366a_3efb;
const NAV_VERTICAL: u32 = 0x2ce3_50b0;
const NAV_HORIZONTAL: u32 = 0x9f0b_45ea;
const ADJUST_VERTICAL: u32 = 0x7a6b_c5a2;
const ADJUST_HORIZONTAL: u32 = 0xcfd6_4fee;
const PRE_ACCEPT: u32 = 0x234c_3672;
const ACCEPT_HOLD: u32 = 0xd699_b0c8;
const BACK_HOLD: u32 = 0x687d_9319;
const EXIT_MENU: u32 = 0xb444_acae;
const EDIT_MESSAGES: [u32; 9] = [
    NAV_SECONDARY,
    NAV_VERTICAL,
    NAV_HORIZONTAL,
    ADJUST_VERTICAL,
    ADJUST_HORIZONTAL,
    PRE_ACCEPT,
    ACCEPT_HOLD,
    BACK_HOLD,
    EXIT_MENU,
];
#[cfg(not(test))]
unsafe extern "C" {
    fn cr_editor_navigation() -> bool;
    fn cr_editor_released() -> bool;
    fn cr_pointer_down() -> bool;
}

// FocusLinearIndex is the widget's zero-based item ordinal. Headers and
// spacers are layout, not items. Locked items still take focus; hidden ones don't.
fn positions(s: &Screen, cat: u32, linear: u32) -> Option<(Option<usize>, usize, u32)> {
    let tab = s.tabs.iter().find(|t| t.cat_id == cat)?;
    let (mut ix, mut first, mut requested) = (None, None, 0);
    for (pos, i) in tab
        .sections
        .iter()
        .flat_map(|sec| sec.rows.iter().copied())
        .filter(|&i| s.rows[i].visibility != HIDDEN)
        .enumerate()
    {
        first.get_or_insert(i);
        if s.rows[i].flags & FOCUS != 0 {
            requested = pos as u32;
        }
        if pos == linear as usize {
            ix = Some(i);
        }
    }
    Some((ix, first?, requested))
}
#[derive(PartialEq, Debug)]
enum Dispatch {
    Pass,
    Handled,
    Post(u32, usize, u32),
}
fn dispatch(s: &Screen, cat: u32, line: u32, msg: u32, editor_navigation: bool) -> Dispatch {
    use Dispatch::*;
    let Some((ix, first, _)) = positions(s, cat, line) else {
        return Pass;
    };
    let first_row = &s.rows[first];
    let flags = first_row.flags;
    // During a draft the editor owns the keyboard, including release events.
    // Only affirmative controller or pointer activity may navigate the widgets.
    // Backspace and pad Back can share the same native command. The tick
    // recognizes Escape and B/Circle itself, even during a mouse click.
    if flags & TYPING != 0
        && (!editor_navigation
            || matches!(
                msg,
                BACK | BACK_HOLD | EXIT_MENU | DEFAULT_ONE | DEFAULT_ALL
            ))
    {
        return Handled;
    }
    // B/Circle is assignable and can be part of a chord. While capturing a
    // controller, the raw editor consumes it; Back still cancels the review.
    if flags & RECORDING != 0 && (msg != BACK || flags & PAD_CAPTURE != 0) {
        return Handled;
    }
    if msg == BACK {
        return if flags & CHILD != 0 {
            Post(7, first, first_row.token)
        } else {
            Pass
        };
    }
    if msg == DEFAULT_ALL {
        let i = ix.unwrap_or(first);
        return if flags & RESET_ALL != 0 {
            Post(9, i, s.rows[i].token)
        } else {
            Handled
        };
    }
    let Some(i) = ix else {
        return if matches!(msg, DEFAULT_ONE | ACCEPT) {
            Handled
        } else {
            Pass
        };
    };
    let row = &s.rows[i];
    if msg == DEFAULT_ONE {
        return if row.visibility == ENABLED && row.flags & RESET != 0 {
            Post(8, i, row.token)
        } else {
            Handled
        };
    }
    if msg == ACCEPT && row.visibility == ENABLED {
        if row.kind == 2 {
            return Post(3, i, row.token);
        }
        if row.flags & EXACT != 0 {
            return Post(6, i, row.token);
        }
    }
    Pass
}
unsafe fn radio_input(message: *mut c_void) -> bool {
    if message.is_null() || !active() {
        return false;
    }
    let cat = CATEGORY.load(Ordering::Acquire);
    type IsA = unsafe extern "system" fn(*mut c_void, *const u32) -> u8;
    let is_a: IsA = unsafe { std::mem::transmute(**(message as *const *const usize)) };
    let editing = screen_lock()
        .as_ref()
        .is_some_and(|s| s.rows.last().is_some_and(|r| r.flags & TYPING != 0));
    let Some(msg) = [ACCEPT, BACK, DEFAULT_ONE, DEFAULT_ALL, NAV_PAGE, NAV_ALL]
        .into_iter()
        .chain(editing.then_some(EDIT_MESSAGES).into_iter().flatten())
        .find(|key| unsafe { is_a(message, key) != 0 })
    else {
        return false;
    };
    // Enter/Escape are handled on the tick. Don't let the matching native
    // release immediately reopen the row or back out of the parent tab.
    #[cfg(not(test))]
    if matches!(msg, ACCEPT | BACK) && unsafe { cr_editor_released() } {
        return true;
    }
    if cat == 0 {
        return editing || matches!(msg, DEFAULT_ALL | DEFAULT_ONE);
    }
    let line = LINEAR.load(Ordering::Acquire);
    let decision = {
        let guard = screen_lock();
        let Some(s) = guard.as_ref() else {
            return false;
        };
        #[cfg(not(test))]
        let editor_navigation = editing && unsafe { cr_editor_navigation() };
        #[cfg(test)]
        let editor_navigation = false;
        dispatch(s, cat, line, msg, editor_navigation)
    };
    match decision {
        Dispatch::Pass => matches!(msg, DEFAULT_ALL | DEFAULT_ONE),
        Dispatch::Handled => true,
        Dispatch::Post(kind, i, token) => {
            // A pointer press over a meter belongs to its native drag behavior.
            #[cfg(not(test))]
            if kind == 6 && unsafe { cr_pointer_down() } {
                return false;
            }
            if !crate::enqueue(kind, i as u32, 1, token) {
                crate::log("radio page command dropped: event queue full");
            }
            true
        }
    }
}
pub(crate) unsafe extern "system" fn hook_ui_command(
    bindings: *mut c_void,
    msg: *mut c_void,
) -> u8 {
    if unsafe { radio_input(msg) } {
        return 1;
    }
    type Orig = unsafe extern "system" fn(*mut c_void, *mut c_void) -> u8;
    let orig: Orig = unsafe { std::mem::transmute(ORIG_UI_COMMAND.load(Ordering::Acquire)) };
    unsafe { orig(bindings, msg) }
}

// VISE returns a full C int, not the byte used by the game's direct path.
// The normal pause list, VISE pages, and unhandled radio actions must reach
// the provider exactly once, with the same arguments and result.
pub(crate) unsafe extern "system" fn hook_vise_command(
    bindings: *mut c_void,
    msg: *mut c_void,
) -> i32 {
    if unsafe { radio_input(msg) } {
        return 1;
    }
    type Orig = unsafe extern "system" fn(*mut c_void, *mut c_void) -> i32;
    let orig: Orig = unsafe { std::mem::transmute(ORIG_UI_COMMAND.load(Ordering::Acquire)) };
    unsafe { orig(bindings, msg) }
}

unsafe fn bind_page_state(this: *mut c_void, cat: u32, refocus: bool) {
    let state = screen_lock().as_ref().and_then(|s| {
        let (_, first, pos) = positions(s, cat, 0)?;
        Some((s.rows[first].flags & RESET_ALL != 0, pos))
    });
    let Some((all, position)) = state else { return };
    let base = IMAGE_BASE.load(Ordering::Acquire);
    if base == 0 {
        return;
    }
    let path = (this as usize + 0xe00) as *mut c_void;
    type PushBool = unsafe extern "system" fn(*mut u8, u8, *mut c_void, u32);
    type PushInt = unsafe extern "system" fn(*mut i32, i32, *mut c_void, u32);
    unsafe {
        let enabled: PushBool = std::mem::transmute(base + RVA_PUSH_BOOL);
        let prop = (this as usize + 0x1b81) as *mut u8;
        if *prop != u8::from(all) {
            enabled(prop, u8::from(all), path, RESTORE_ALL_ENABLED);
        }
        if refocus {
            let set: PushInt = std::mem::transmute(base + RVA_PUSH_I32);
            set(
                (this as usize + 0x1b70) as *mut i32,
                position as i32,
                path,
                FOCUSED_INDEX,
            );
        }
    }
}

pub(crate) unsafe extern "system" fn hook_screen_update(this: *mut c_void) {
    let ours = !this.is_null() && ACTIVE_MENU.load(Ordering::Acquire) == this as usize && active();
    let mut refresh_desc = false;
    if ours {
        let rebuild = refresh_model();
        if DIRTY.swap(false, Ordering::AcqRel) {
            let page = this as usize + 0x1008;
            let cat = unsafe { *((page + 0x22C) as *const u32) };
            if is_our_category(cat) {
                refresh_desc = true;
                let refocus = rebuild == Some(cat);
                if refocus {
                    // Called only from screen update, never inside an item's own callback.
                    unsafe {
                        fill_page(page as *mut c_void, &cat, false);
                    }
                }
                unsafe {
                    *((page + 0x230) as *mut u8) = 1;
                    *((this as usize + 0x1B8C) as *mut u8) = 1;
                    if refocus {
                        bind_page_state(this, cat, true);
                    }
                }
            }
        }
    }
    type Orig = unsafe extern "system" fn(*mut c_void);
    let orig: Orig = unsafe { std::mem::transmute(ORIG_SCREEN_UPDATE.load(Ordering::Acquire)) };
    unsafe { orig(this) };
    if ours && ACTIVE_MENU.load(Ordering::Acquire) == this as usize {
        let cat = unsafe { *((this as usize + 0x1008 + 0x22c) as *const u32) };
        // Native input owns FocusedItemIndex. Never overwrite the index it
        // just reported with a requested position after a page transition.
        if refresh_desc || CATEGORY.load(Ordering::Acquire) != cat {
            unsafe {
                bind_page_state(this, cat, false);
            }
        }
        let line = unsafe { *((this as usize + 0x1b70) as *const u32) };
        LINEAR.store(line, Ordering::Release);
        CATEGORY.store(cat, Ordering::Release);
    } else {
        refresh_desc = false;
    }
    // `page_model->vtable[4]` clears `page_model + 0x230` before `item_refresh` checks it, so
    // `0x239ac30` skips `refresh_description (0x239b480)` when the row count didn't change.
    if refresh_desc {
        let base = IMAGE_BASE.load(Ordering::Acquire);
        if base != 0 {
            type RefreshDesc = unsafe extern "system" fn(*mut c_void);
            let refresh: RefreshDesc =
                unsafe { std::mem::transmute(base + RVA_REFRESH_DESCRIPTION) };
            unsafe { refresh(this) };
        }
    }
}

/// `the settings app exit slot`: the Settings app closes; the next one is the title's own.
pub(crate) unsafe extern "system" fn hook_settings_app_exit(
    app: *mut c_void,
    a1: usize,
    a2: usize,
    a3: usize,
) -> usize {
    let radio = ACTIVE_SCREEN.swap(SCREEN_NONE, Ordering::AcqRel) == SCREEN_RADIO;
    if radio {
        crate::enqueue(2, 0, 0, 0);
        // Legacy landing may reattach inside the original exit. VISE can
        // reset selection during that call, so restore its row afterwards.
        if !crate::pause_entries::official() {
            crate::pause_entries::return_to_radio(false);
        }
    }
    CATEGORY.store(0, Ordering::Release);
    ACTIVE_MENU.store(0, Ordering::Release);
    *screen_lock() = None;
    DIRTY.store(false, Ordering::Release);
    type Orig = unsafe extern "system" fn(*mut c_void, usize, usize, usize) -> usize;
    let orig: Orig = unsafe { std::mem::transmute(ORIG_SETTINGS_APP_EXIT.load(Ordering::Acquire)) };
    let result = unsafe { orig(app, a1, a2, a3) };
    // A synchronous rebuild clears VISE's selection. Return ownership to
    // the host after that rebuild, not just before it.
    if radio && release_page() && crate::pause_entries::official() {
        unsafe { crate::pause_entries::after_radio_exit() };
    }
    result
}

/// Prepares the items' vtables; the hooks are placed by `pause_entries::install`.
pub(crate) fn init(base: usize) {
    IMAGE_BASE.store(base, Ordering::Release);
    let _ = VTABLES.set(build_vtables(base));
    let _ = CLOCK.set(std::time::Instant::now());
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::{Event, Wire, cr_poll, cr_publish};
    use std::ffi::CStr;

    #[test]
    fn radio_tab_titles_are_passed_to_native_category_constructor() {
        unsafe extern "system" fn capture(
            ctx: *mut c_void,
            id: *const u32,
            key: u32,
            title: u32,
            style: u32,
        ) {
            let output = unsafe { &mut *ctx.cast::<Vec<(u32, u32, u32, u32)>>() };
            output.push((unsafe { *id }, key, title, style));
        }
        let labels = [
            "PLAYBACK",
            "SOURCES",
            "WORLD",
            "APPEARANCE",
            "CONTROLS",
            "ADVANCED",
        ];
        let ids: Vec<_> = (0..6).map(|n| HASH_PREFIX | (0x300 + n)).collect();
        for (&id, label) in ids.iter().zip(labels) {
            set_text(id, label);
        }
        let mut output = Vec::<(u32, u32, u32, u32)>::new();
        unsafe {
            add_radio_tabs(std::ptr::addr_of_mut!(output).cast(), &ids, capture);
        }
        assert_eq!(output.len(), 6);
        for ((id, key, title, style), name) in output.into_iter().zip(labels) {
            assert_eq!((key, title, style), (id, id, DEFAULT_TAB_STYLE));
            assert_eq!(
                unsafe { CStr::from_ptr(text_for(title).unwrap()) }
                    .to_str()
                    .unwrap(),
                name
            );
        }
    }

    #[test]
    fn native_descending_sort_shows_settings_before_editor() {
        let mut sections = [
            ("VOLUME", priority(0)),
            ("PLAYBACK", priority(1)),
            ("EDITOR", priority(2)),
        ];
        sections.sort_by_key(|x| std::cmp::Reverse(x.1));
        assert_eq!(sections.map(|x| x.0), ["VOLUME", "PLAYBACK", "EDITOR"]);
        let mut rows = [("Wheel volume", priority(0)), ("Shortcut", priority(1))];
        rows.sort_by_key(|x| std::cmp::Reverse(x.1));
        assert_eq!(rows[0].0, "Wheel volume");
    }

    #[test]
    fn radio_commands_use_native_linear_indices_and_keep_real_resets_isolated() {
        use Dispatch::*;
        let row = |kind, flags, visibility| Row {
            kind,
            flags,
            visibility,
            token: 42,
            current: 0,
            count: 2,
            minimum: 0,
            step: 1,
            label_slot: 0,
            desc_slot: 0,
        };
        let mut s = Screen {
            tabs: vec![ScreenTab {
                cat_id: 10,
                sections: vec![
                    ScreenSection {
                        title_slot: 1,
                        rows: vec![0, 1, 2],
                    },
                    ScreenSection {
                        title_slot: 2,
                        rows: vec![3, 4],
                    },
                ],
            }],
            rows: vec![
                row(1, RESET | EXACT | RESET_ALL, ENABLED),
                row(0, RESET, HIDDEN),
                row(0, RESET, LOCKED),
                row(2, FOCUS, ENABLED),
                row(0, RESET, ENABLED),
            ],
        };
        assert_eq!(positions(&s, 10, 2), Some((Some(3), 0, 2)));
        assert_eq!(dispatch(&s, 10, 0, ACCEPT, false), Post(6, 0, 42));
        assert_eq!(dispatch(&s, 10, 0, DEFAULT_ONE, false), Post(8, 0, 42));
        assert_eq!(dispatch(&s, 10, 1, DEFAULT_ONE, false), Handled);
        assert_eq!(dispatch(&s, 10, 2, ACCEPT, false), Post(3, 3, 42));
        assert_eq!(dispatch(&s, 10, 3, ACCEPT, false), Pass);
        assert_eq!(dispatch(&s, 10, 3, DEFAULT_ALL, false), Post(9, 4, 42));
        assert_eq!(dispatch(&s, 10, 0, BACK, false), Pass);
        assert_eq!(dispatch(&s, 11, 1, ACCEPT, false), Pass);
        // Regression: the first two rows are Local Files and YouTube Links.
        // The Spotify toggle in the next section must not launch either.
        s.rows[0] = row(2, 0, ENABLED);
        s.rows[1] = row(2, 0, ENABLED);
        s.rows[2] = row(0, 0, HIDDEN);
        s.rows[3] = row(0, 0, ENABLED);
        assert_eq!(dispatch(&s, 10, 0, ACCEPT, false), Post(3, 0, 42));
        assert_eq!(dispatch(&s, 10, 1, ACCEPT, false), Post(3, 1, 42));
        assert_eq!(dispatch(&s, 10, 2, ACCEPT, false), Pass);
        assert_eq!(dispatch(&s, 10, 0, DEFAULT_ONE, false), Handled);
        assert_eq!(dispatch(&s, 10, 0, DEFAULT_ALL, false), Handled);
        assert_eq!(dispatch(&s, 10, 40, ACCEPT, false), Handled);
        s.rows[0].flags = CHILD | TYPING;
        s.rows[3] = row(2, CHILD | TYPING, ENABLED);
        // The UI may fire on key release. No held key must NOT mean
        // that a Backspace, Space, Q or Tab should control the menu.
        for message in [BACK, ACCEPT, DEFAULT_ONE, DEFAULT_ALL, NAV_ALL, NAV_PAGE]
            .into_iter()
            .chain(EDIT_MESSAGES)
        {
            assert_eq!(dispatch(&s, 10, 2, message, false), Handled);
        }
        for message in [BACK, BACK_HOLD, EXIT_MENU, DEFAULT_ONE, DEFAULT_ALL] {
            assert_eq!(dispatch(&s, 10, 2, message, true), Handled);
        }
        assert_eq!(dispatch(&s, 10, 2, ACCEPT, true), Post(3, 3, 42));
        s.rows[0].flags = CHILD | RECORDING;
        assert_eq!(dispatch(&s, 10, 2, ACCEPT, false), Handled);
        assert_eq!(dispatch(&s, 10, 2, BACK, false), Post(7, 0, 42));
        s.rows[0].flags |= PAD_CAPTURE;
        assert_eq!(dispatch(&s, 10, 2, BACK, false), Handled);
    }
    fn exercise_shared_input() {
        // Fake messages use the same IsA interface as the native widgets.
        #[repr(C)]
        struct Message {
            methods: *const usize,
            key: u32,
        }
        unsafe extern "system" fn is_a(msg: *mut c_void, key: *const u32) -> u8 {
            unsafe { u8::from((*msg.cast::<Message>()).key == *key) }
        }
        unsafe extern "system" fn host(calls: *mut c_void, msg: *mut c_void) -> i32 {
            unsafe { *calls.cast::<usize>() += 1 };
            if msg.is_null() { -37 } else { 0x10a }
        }
        let methods = [is_a as *const () as usize];
        let mut msg = Message { methods: methods.as_ptr(), key: ACCEPT };
        let input = std::ptr::from_mut(&mut msg).cast();
        let mut calls = 0usize;
        let ctx = std::ptr::from_mut(&mut calls).cast();
        let old = ORIG_UI_COMMAND.swap(host as *const () as usize, Ordering::AcqRel);
        let cat = screen_lock().as_ref().unwrap().tabs[1].cat_id;
        let prev = CATEGORY.swap(cat, Ordering::AcqRel);
        let line = LINEAR.swap(0, Ordering::AcqRel);
        ACTIVE_SCREEN.store(SCREEN_NONE, Ordering::Release);
        assert_eq!(unsafe { hook_vise_command(ctx, input) }, 0x10a);
        ACTIVE_SCREEN.store(SCREEN_RADIO, Ordering::Release);
        assert_eq!(unsafe { hook_vise_command(ctx, input) }, 1);
        let mut event = Event { kind: 0, row: 0, value: 0, token: 0 };
        assert!(unsafe { cr_poll(&mut event) });
        assert_eq!((event.kind, event.row, event.token), (3, 2, 17));
        assert!(!unsafe { cr_poll(&mut event) });
        let mut back = Message { methods: methods.as_ptr(), key: BACK };
        let input = std::ptr::from_mut(&mut back).cast();
        assert_eq!(unsafe { hook_vise_command(ctx, input) }, 0x10a);
        assert_eq!(unsafe { hook_vise_command(ctx, std::ptr::null_mut()) }, -37);
        assert_eq!(calls, 3);

        // VISE 0.5 routes only the event, never an original handler. The
        // same widget edit runs once. Stock Back remains a pass-through.
        crate::pause_entries::set_official_for_test(true);
        crate::READY.store(true, Ordering::Release);
        ACTIVE_SCREEN.store(SCREEN_NONE, Ordering::Release);
        cr_request_settings();
        assert_eq!(take_pending(), SCREEN_RADIO);
        assert_eq!(take_pending(), SCREEN_NONE);
        assert!(!unsafe { cr_settings_input(input) });
        ACTIVE_SCREEN.store(SCREEN_RADIO, Ordering::Release);
        assert!(!unsafe { cr_settings_input(input) });
        assert!(unsafe { cr_settings_input(std::ptr::from_mut(&mut msg).cast()) });
        assert!(unsafe { cr_poll(&mut event) });
        assert_eq!((event.kind, event.row, event.token), (3, 2, 17));
        assert!(!unsafe { cr_poll(&mut event) });
        assert_eq!(calls, 3);
        crate::READY.store(false, Ordering::Release);
        crate::pause_entries::set_official_for_test(false);
        CATEGORY.store(prev, Ordering::Release);
        LINEAR.store(line, Ordering::Release);
        ORIG_UI_COMMAND.store(old, Ordering::Release);
    }

    #[test]
    fn profile_widgets_and_session_boundaries() {
        let row = |kind, current, max| Wire {
            tab: c"PLAYBACK".as_ptr(),
            section: c"VOLUME".as_ptr(),
            label: c"Level".as_ptr(),
            help: c"Default: 90%.".as_ptr(),
            kind,
            current,
            max,
            availability: 1,
            token: 17,
            flags: 0,
            minimum: 0,
            step: 1,
        };
        let mut rows = [row(1, 73, 100), row(0, 1, 1), row(2, 0, 1)];
        rows[0].minimum = 1;
        rows[2].tab = c"SOURCES".as_ptr();
        rows[2].section = c"FILES".as_ptr();
        assert!(unsafe { cr_publish(rows.as_ptr(), rows.len()) });
        let view = build(SCREEN_RADIO);
        assert_eq!(view.tabs.len(), 2);
        assert_eq!(view.tabs[0].sections[0].rows, vec![0, 1]);
        let hash = HASH_PREFIX | view.rows[0].desc_slot;
        assert_eq!(
            unsafe { CStr::from_ptr(text_for(hash | HASH_GEN_BIT).unwrap()) },
            c"Default: 90%."
        );
        assert!(text_for(HASH_SETTINGS_SCREEN_TITLE).is_none());
        *screen_lock() = Some(view);
        ACTIVE_SCREEN.store(SCREEN_RADIO, Ordering::Release);
        assert_eq!(
            unsafe { CStr::from_ptr(text_for(HASH_SETTINGS_SCREEN_TITLE).unwrap()) },
            c"FortuN Enhanced Radio"
        );
        exercise_shared_input();
        let vt = Box::leak(Box::new(build_vtables(0)));
        let s = alloc_slider(vt, 0, 0, 101, 0, 0, false).cast::<NativeSliderItem>();
        let t = alloc_toggle(vt, 1, 0, 0, true, KIND_ROW, 1, false).cast::<NativeToggleItem>();
        unsafe {
            slider_init(s);
            assert_eq!((*s).value, 73);
            assert_eq!((*s).max, 100);
            for value in [72, 71, 59] {
                (*s).value = value;
                slider_on_apply(std::ptr::addr_of_mut!((*s).iface_vtable).cast());
            }
            (*t).bool_value = 0;
            toggle_on_change(
                std::ptr::addr_of_mut!((*t).binding).cast(),
                0,
                0,
                std::ptr::addr_of_mut!((*t).bool_value).cast(),
            );
            slider_dtor(s, 1);
            toggle_dtor(t, 1);
        }
        row_set(2, 1);
        assert_eq!(row_current(2), 0);
        let mut e = Event {
            kind: 0,
            row: 0,
            value: 0,
            token: 0,
        };
        for expected in [(4, 0, 59), (3, 1, 0), (3, 2, 1)] {
            assert!(unsafe { cr_poll(&mut e) });
            assert_eq!((e.kind, e.row, e.value), expected);
            assert_eq!(e.token, 17);
        }
        rows[0].availability = 0;
        assert!(unsafe { cr_publish(rows.as_ptr(), 3) });
        refresh_model();
        row_set(0, 70);
        assert!(!unsafe { cr_poll(&mut e) });
        assert_eq!(row_current(0), 73);
        rows[2].availability = 2;
        assert!(unsafe { cr_publish(rows.as_ptr(), 3) });
        refresh_model();
        let locked = alloc_slider(vt, priority(0), 0, 101, 0, 0, true).cast::<NativeSliderItem>();
        let draft = alloc_toggle(vt, priority(1), 0, 0, false, KIND_ROW, 2, true)
            .cast::<NativeToggleItem>();
        unsafe {
            assert_eq!(slider_vis(locked), 1);
            assert_eq!((*locked).vis_state, LOCKED);
            assert_eq!(toggle_vis(draft), 0);
            assert_eq!((*draft).vis_state, HIDDEN);
            row_set(2, 1);
            assert!(!cr_poll(&mut e));
            rows[0].availability = 1;
            rows[2].availability = 1;
            assert!(cr_publish(rows.as_ptr(), 3));
            refresh_model();
            assert_eq!(slider_vis(locked), 1);
            assert_eq!((*locked).env_locked, 0);
            assert_eq!(toggle_vis(draft), 1);
            assert_eq!((*draft).vis_state, ENABLED);
            assert_eq!((*draft).env_locked, 0);
            row_set(2, 1);
            assert!(cr_poll(&mut e));
            assert_eq!((e.kind, e.row, e.value), (3, 2, 1));
            slider_dtor(locked, 1);
            toggle_dtor(draft, 1);
        }
        rows[0].flags = RESET | RESET_ALL | EXACT;
        rows[1].flags = RESET | RESET_ALL;
        rows[2].flags = RESET_ALL;
        assert!(unsafe { cr_publish(rows.as_ptr(), 3) });
        assert_eq!(refresh_model(), None);
        let cats: Vec<_> = screen_lock()
            .as_ref()
            .unwrap()
            .tabs
            .iter()
            .map(|t| t.cat_id)
            .collect();
        let bar = make_widget(vt, 1, 0, 1, 101, true, 0, 0).cast::<NativeSliderItem>();
        let choice = make_widget(vt, 2, 1, 3, 2, true, 0, 0).cast::<NativeSliderItem>();
        let link = make_widget(vt, 3, 2, 2, 2, true, 0, 0).cast::<NativeToggleItem>();
        unsafe {
            slider_init(bar);
            assert_eq!(
                (
                    (*bar).widget_type,
                    (*bar).min,
                    (*bar).max,
                    (*bar).value,
                    (*bar).can_restore
                ),
                (0x80F3187A, 1, 101, 74, 1)
            );
            (*bar).value = 91;
            slider_on_apply(std::ptr::addr_of_mut!((*bar).iface_vtable).cast());
            assert!(cr_poll(&mut e));
            assert_eq!((e.kind, e.row, e.value), (4, 0, 90));
            assert_eq!((*choice).widget_type, 0xE87016BD);
            assert_eq!((*link).widget_type, 0xB45C2D5A);
            assert_eq!((*link).binding.transition, BUTTON_TRANSITION);
            slider_dtor(bar, 1);
            slider_dtor(choice, 1);
            toggle_dtor(link, 1);
        }
        let mut child = row(2, 0, 1);
        child.flags = CHILD | FOCUS;
        let mut page = Vec::from(rows);
        page.push(child);
        assert!(unsafe { cr_publish(page.as_ptr(), 4) });
        assert_eq!(refresh_model(), Some(cats[0]));
        {
            let guard = screen_lock();
            let screen = guard.as_ref().unwrap();
            assert_eq!(screen.tabs[0].sections[0].rows, vec![3]);
            assert_eq!(screen.tabs[1].cat_id, cats[1]);
            assert_eq!(
                dispatch(screen, cats[0], 0, ACCEPT, false),
                Dispatch::Post(3, 3, 17)
            );
            assert_eq!(
                dispatch(screen, cats[0], 0, BACK, false),
                Dispatch::Post(7, 3, 17)
            );
        }
        // Verify what the game sees, and the zero-based events returned
        // when the user adjusts a normalized audio or non-unit slider.
        for (min, span, step, at, expected) in [
            (0, 100, 1, 60, 40), // +6 dB -> 0 dB
            (0, 100, 1, 72, 0),  // -12 LUFS -> -30 LUFS
            (0, 100, 1, 40, 100),
            (500, 29500, 100, 3500, 7500),
            (0, 16384, 256, 2048, 4096),
        ] {
            page[3] = row(1, at, span);
            page[3].flags = CHILD | EXACT;
            page[3].minimum = min;
            page[3].step = step;
            assert!(unsafe { cr_publish(page.as_ptr(), 4) });
            refresh_model();
            let meter =
                make_widget(vt, 1, 3, 1, span as usize + 1, true, 0, 0).cast::<NativeSliderItem>();
            unsafe {
                slider_init(meter);
                assert_eq!(
                    ((*meter).min, (*meter).max, (*meter).value, (*meter).step),
                    (min, min + span, min + at, step)
                );
                assert_eq!(
                    ((*meter).value_minus_min, (*meter).max_minus_min),
                    (at, span)
                );
                (*meter).value = expected;
                slider_on_apply(std::ptr::addr_of_mut!((*meter).iface_vtable).cast());
                assert!(cr_poll(&mut e));
                assert_eq!((e.kind, e.row, e.value), (4, 3, expected - min));
                slider_dtor(meter, 1);
            }
        }
        page[3].step = 0;
        assert!(!unsafe { cr_publish(page.as_ptr(), 4) });
        page[3].step = 1;
        page[3].minimum = -12;
        assert!(!unsafe { cr_publish(page.as_ptr(), 4) });
        page[3].minimum = i32::MAX;
        assert!(!unsafe { cr_publish(page.as_ptr(), 4) });
        page[3].minimum = 0;
        page[3].flags = 0;
        assert!(!unsafe { cr_publish(page.as_ptr(), 4) });
        assert!(unsafe { cr_publish(page.as_ptr(), 3) });
        assert_eq!(refresh_model(), Some(cats[0]));
        assert!(!unsafe { cr_publish(page.as_ptr(), 2) });
        ACTIVE_SCREEN.store(SCREEN_NONE, Ordering::Release);
        assert!(text_for(HASH_SETTINGS_SCREEN_TITLE).is_none());
        row_set(2, 1);
        assert!(!unsafe { cr_poll(&mut e) });
    }

    #[test]
    fn radio_and_stock_reach_launch_with_different_requests() {
        // Observe at entry to the original launch, not just after the callback returns.
        unsafe extern "system" fn launch(_: *mut c_void) -> usize {
            take_pending() as usize
        }
        crate::pause_entries::tests::exercise_launch(launch);
        assert_eq!(take_pending(), SCREEN_NONE);
    }
}
