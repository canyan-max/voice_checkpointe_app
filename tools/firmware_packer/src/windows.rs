use std::ffi::{OsStr, OsString, c_void};
use std::os::windows::ffi::{OsStrExt, OsStringExt};
use std::path::{Path, PathBuf};
use std::ptr::{null, null_mut};

#[repr(C)]
struct OpenFileNameW {
    size: u32,
    owner: *mut c_void,
    instance: *mut c_void,
    filter: *const u16,
    custom_filter: *mut u16,
    max_custom_filter: u32,
    filter_index: u32,
    file: *mut u16,
    max_file: u32,
    file_title: *mut u16,
    max_file_title: u32,
    initial_dir: *const u16,
    title: *const u16,
    flags: u32,
    file_offset: u16,
    file_extension: u16,
    default_ext: *const u16,
    custom_data: isize,
    hook: Option<unsafe extern "system" fn(*mut c_void, u32, usize, isize) -> usize>,
    template_name: *const u16,
    reserved: *mut c_void,
    reserved_word: u32,
    flags_ex: u32,
}

#[link(name = "comdlg32")]
unsafe extern "system" {
    fn GetOpenFileNameW(options: *mut OpenFileNameW) -> i32;
    fn GetSaveFileNameW(options: *mut OpenFileNameW) -> i32;
    fn CommDlgExtendedError() -> u32;
}

#[link(name = "user32")]
unsafe extern "system" {
    fn MessageBoxW(owner: *mut c_void, message: *const u16, title: *const u16, kind: u32) -> i32;
}

const OFN_OVERWRITEPROMPT: u32 = 0x0002;
const OFN_NOCHANGEDIR: u32 = 0x0008;
const OFN_PATHMUSTEXIST: u32 = 0x0800;
const OFN_FILEMUSTEXIST: u32 = 0x1000;
const OFN_EXPLORER: u32 = 0x0008_0000;
const MB_ICONERROR: u32 = 0x0010;
const MB_ICONINFORMATION: u32 = 0x0040;

fn wide(value: &OsStr) -> Vec<u16> {
    value.encode_wide().chain([0]).collect()
}

fn dialog(default: Option<&Path>, title: &str, filter: &str) -> Result<Option<PathBuf>, String> {
    let filter = wide(OsStr::new(filter));
    let title = wide(OsStr::new(title));
    let ext = wide(OsStr::new("BIN"));
    let mut file = vec![0u16; 32_768];
    let initial_dir = default
        .and_then(Path::parent)
        .map(|path| wide(path.as_os_str()));
    if let Some(name) = default.and_then(Path::file_name) {
        let name = wide(name);
        file[..name.len()].copy_from_slice(&name);
    }
    let mut options = OpenFileNameW {
        size: size_of::<OpenFileNameW>() as u32,
        owner: null_mut(),
        instance: null_mut(),
        filter: filter.as_ptr(),
        custom_filter: null_mut(),
        max_custom_filter: 0,
        filter_index: 1,
        file: file.as_mut_ptr(),
        max_file: file.len() as u32,
        file_title: null_mut(),
        max_file_title: 0,
        initial_dir: initial_dir.as_ref().map_or(null(), |path| path.as_ptr()),
        title: title.as_ptr(),
        flags: OFN_EXPLORER
            | OFN_NOCHANGEDIR
            | OFN_PATHMUSTEXIST
            | if default.is_some() {
                OFN_OVERWRITEPROMPT
            } else {
                OFN_FILEMUSTEXIST
            },
        file_offset: 0,
        file_extension: 0,
        default_ext: ext.as_ptr(),
        custom_data: 0,
        hook: None,
        template_name: null(),
        reserved: null_mut(),
        reserved_word: 0,
        flags_ex: 0,
    };

    // The buffers and options above remain alive for the duration of each synchronous call.
    let selected = unsafe {
        if default.is_some() {
            GetSaveFileNameW(&mut options)
        } else {
            GetOpenFileNameW(&mut options)
        }
    };
    if selected == 0 {
        let error = unsafe { CommDlgExtendedError() };
        return if error == 0 {
            Ok(None)
        } else {
            Err(format!("文件对话框出错：0x{error:04X}"))
        };
    }
    let end = file
        .iter()
        .position(|&unit| unit == 0)
        .unwrap_or(file.len());
    Ok(Some(PathBuf::from(OsString::from_wide(&file[..end]))))
}

pub fn select_bin() -> Result<Option<PathBuf>, String> {
    dialog(
        None,
        "卡口语音固件打包 · 选择 Keil 原始 APP BIN",
        "固件 BIN (*.bin)\0*.bin\0",
    )
}

pub fn select_key() -> Result<Option<PathBuf>, String> {
    dialog(
        None,
        "选择发布者的签名私钥",
        "签名私钥 (*.key)\0*.key\0所有文件 (*.*)\0*.*\0",
    )
}

pub fn save_bin(default: &Path, title: &str) -> Result<Option<PathBuf>, String> {
    dialog(Some(default), title, "固件 BIN (*.bin)\0*.bin\0")
}

pub fn notify(message: &str, error: bool) {
    let message = wide(OsStr::new(message));
    let title = wide(OsStr::new("卡口语音固件打包"));
    let icon = if error {
        MB_ICONERROR
    } else {
        MB_ICONINFORMATION
    };
    unsafe { MessageBoxW(null_mut(), message.as_ptr(), title.as_ptr(), icon) };
}
