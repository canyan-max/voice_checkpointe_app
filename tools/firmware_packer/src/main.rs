#![windows_subsystem = "windows"]

mod package;
mod windows;

use ed25519_dalek::SigningKey;
use std::ffi::OsStr;
use std::fs::{self, File, OpenOptions};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use zeroize::Zeroizing;

fn read_package(input: &Path, version: u32, key: Option<&SigningKey>) -> Result<Vec<u8>, String> {
    let mut image = Vec::new();
    File::open(input)
        .and_then(|file| {
            file.take(package::MAX_IMAGE_SIZE as u64 + 1)
                .read_to_end(&mut image)
        })
        .map_err(|e| format!("读取原始 BIN 失败：{e}"))?;
    match key {
        Some(key) => package::pack_signed(&image, version, key),
        None => package::pack_legacy(&image, version),
    }
}

fn read_key(path: &Path) -> Result<SigningKey, String> {
    let mut seed = Zeroizing::new([0u8; 32]);
    let mut file = File::open(path).map_err(|e| format!("打开签名私钥失败：{e}"))?;
    file.read_exact(seed.as_mut())
        .map_err(|e| format!("读取签名私钥失败：{e}"))?;
    if file
        .read(&mut [0u8; 1])
        .map_err(|e| format!("读取签名私钥失败：{e}"))?
        != 0
    {
        return Err("签名私钥文件必须是 32 字节。".into());
    }
    Ok(SigningKey::from_bytes(&seed))
}

fn save_new(path: &Path, bytes: &[u8]) -> Result<(), String> {
    OpenOptions::new()
        .write(true)
        .create_new(true)
        .open(path)
        .and_then(|mut file| file.write_all(bytes))
        .map_err(|e| format!("写入 {} 失败：{e}", path.display()))
}

fn keygen(private: &Path, public: &Path) -> Result<(), String> {
    let mut seed = Zeroizing::new([0u8; 32]);
    getrandom::fill(seed.as_mut()).map_err(|e| format!("生成随机私钥失败：{e}"))?;
    let key = SigningKey::from_bytes(&seed);
    save_new(private, seed.as_ref())?;
    save_new(public, key.verifying_key().as_bytes())
}

fn save_package(
    input: &Path,
    key_path: Option<&Path>,
    output: &Path,
    data: &[u8],
) -> Result<(), String> {
    let source = fs::canonicalize(input).map_err(|e| format!("无法定位原始 BIN：{e}"))?;
    if let Ok(destination) = fs::canonicalize(output) {
        if destination == source {
            return Err("输出文件不能覆盖原始 BIN，请选择另一个目录。".into());
        }
        if let Some(key_path) = key_path
            && destination
                == fs::canonicalize(key_path).map_err(|e| format!("无法定位私钥：{e}"))?
        {
            return Err("输出文件不能覆盖签名私钥。".into());
        }
    }
    fs::write(output, data).map_err(|e| format!("写入升级包失败：{e}"))
}

fn gui(version: u32) -> Result<(), String> {
    let Some(input) = windows::select_bin()? else {
        return Ok(());
    };
    let Some(key_path) = windows::select_key()? else {
        return Ok(());
    };
    let data = read_package(&input, version, Some(&read_key(&key_path)?))?;
    let title = format!(
        "签名并保存（软件版本 {}）",
        package::version_string(version)
    );
    let Some(output) = windows::save_bin(&input.with_file_name("UPDATE.BIN"), &title)? else {
        return Ok(());
    };
    save_package(&input, Some(&key_path), &output, &data)?;
    windows::notify(
        &format!("打包完成：\n{}\n\n{} 字节", output.display(), data.len()),
        false,
    );
    Ok(())
}

fn parse_version_arg(arg: &OsStr) -> Result<u32, String> {
    package::parse_version(arg.to_str().ok_or("软件版本应为 主.次.修订。")?)
}

fn cli_pack(args: &[std::ffi::OsString], key_path: Option<&Path>) -> Result<(), String> {
    let (input, output, version) = match args {
        [input, output] => (input, output, package::DEFAULT_VERSION),
        [input, output, version] => (input, output, parse_version_arg(version)?),
        _ => return Err("参数缺少 INPUT.BIN、UPDATE.BIN 或可选的版本号。".into()),
    };
    let input = PathBuf::from(input);
    let output = Path::new(output);
    let key = key_path.map(read_key).transpose()?;
    save_package(
        &input,
        key_path,
        output,
        &read_package(&input, version, key.as_ref())?,
    )
}

fn main() {
    let args: Vec<_> = std::env::args_os().skip(1).collect();
    let cli_result = match args.as_slice() {
        [flag, private, public] if flag == "--keygen" => {
            Some(keygen(Path::new(private), Path::new(public)))
        }
        [flag, rest @ ..] if flag == "--pack-legacy" => Some(cli_pack(rest, None)),
        [flag, key, rest @ ..] if flag == "--pack-signed" => {
            Some(cli_pack(rest, Some(Path::new(key))))
        }
        _ => None,
    };
    if let Some(result) = cli_result {
        if let Err(error) = result {
            eprintln!("{error}");
            std::process::exit(1);
        }
        return;
    }
    let result = match args.as_slice() {
        [] => gui(package::DEFAULT_VERSION),
        [flag, version] if flag == "--version" => parse_version_arg(version).and_then(gui),
        _ => Err("双击打开图形界面，或用 --version 1.0.0 指定版本。".into()),
    };
    if let Err(error) = result {
        windows::notify(&error, true);
        std::process::exit(1);
    }
}
