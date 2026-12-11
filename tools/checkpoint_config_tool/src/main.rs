use encoding_rs::GBK;
use serde::{Deserialize, Serialize};
use std::ffi::OsString;
use std::fs::{self, OpenOptions};
use std::io::Write;
use std::path::{Path, PathBuf};
use std::process::ExitCode;

// Keep the portable CPCF format in sync with 02_Service/checkpoint_config_storage.c.
const MAGIC: &[u8; 4] = b"CPCF";
const VERSION_V1: u8 = 1;
const VERSION_V2: u8 = 2;
const ITEMS: usize = 3;
const VOICE_MAX: usize = 400;
const DISPLAY_MAX_V1: usize = 200;
const DISPLAY_MAX: usize = 400;
const HEADER_V1: usize = 10;
const HEADER_V2: usize = 13;
const BODY_OVERHEAD: usize = ITEMS * 4 + 4; // Text lengths and trailing CRC32.
const MIN_SIZE: usize = HEADER_V1 + BODY_OVERHEAD;
const MAX_SIZE: usize = HEADER_V2 + BODY_OVERHEAD + ITEMS * (VOICE_MAX + DISPLAY_MAX);
const LED_MODE_DEFAULT: u8 = 1;
const VOLUME_DEFAULT: u8 = 0;
const FEATURE_MASK: u8 = 0x07; // Display, speaker, and LED.
const EMPTY_TEXT: &str = "无播报内容";
const HELP: &str = "用法：
  checkpoint_config_tool show   checkpoint.cfg
  checkpoint_config_tool decode checkpoint.cfg [checkpoint.json]
  checkpoint_config_tool encode checkpoint.json [checkpoint.cfg] [--force]
  checkpoint_config_tool init   [checkpoint.json]

不指定输出时，decode / encode 在输入文件旁生成对应扩展名的文件。
show / decode 兼容 CPCF V1 和 V2，encode 生成 V2。
encode 仅在指定 --force 时覆盖已有输出。";

type ToolResult<T> = Result<T, String>;

#[derive(Default, Deserialize, Serialize)]
#[serde(default, deny_unknown_fields)]
struct Item {
    voice: String,
    display: String,
}

#[derive(Deserialize, Serialize)]
#[serde(default, deny_unknown_fields)]
struct Config {
    device_id: u8,
    voice_repeat: u8,
    display_repeat: u8,
    pir_enabled: bool,
    pir_item: u8,
    led_mode: u8,
    volume_level: u8,
    features: u8,
    items: Vec<Item>,
}

impl Default for Config {
    fn default() -> Self {
        Self {
            device_id: 0x02,
            voice_repeat: 1,
            display_repeat: 1,
            pir_enabled: true,
            pir_item: 1,
            led_mode: LED_MODE_DEFAULT,
            volume_level: VOLUME_DEFAULT,
            features: FEATURE_MASK,
            items: Vec::new(),
        }
    }
}

impl Config {
    fn validate(&self) -> ToolResult<()> {
        if self.voice_repeat > 16 || self.display_repeat > 16 {
            return Err("播报、显示次数必须在 0～16 之间".into());
        }
        if !(1..=ITEMS as u8).contains(&self.pir_item) {
            return Err("PIR 条目必须在 1～3 之间".into());
        }
        if self.led_mode > 1 {
            return Err("灯效必须是 0（慢闪）或 1（快闪）".into());
        }
        if self.volume_level > 31 {
            return Err("音量必须在 0～31 之间".into());
        }
        if self.features & !FEATURE_MASK != 0 {
            return Err("功能开关只能使用 bit 0～2（数值 0～7）".into());
        }
        if self.items.len() > ITEMS {
            return Err("配置最多包含 3 个条目".into());
        }
        Ok(())
    }

    fn encode(&self) -> ToolResult<Vec<u8>> {
        self.validate()?;
        let mut bytes = Vec::new();
        bytes.extend_from_slice(MAGIC);
        bytes.extend_from_slice(&[
            VERSION_V2,
            self.device_id,
            self.voice_repeat,
            self.display_repeat,
            u8::from(self.pir_enabled),
            self.pir_item,
            self.led_mode,
            self.volume_level,
            self.features,
        ]);
        let empty = Item::default();
        for i in 0..ITEMS {
            let item = self.items.get(i).unwrap_or(&empty);
            write_text(&mut bytes, &item.voice, VOICE_MAX, i + 1, "语音")?;
            write_text(&mut bytes, &item.display, DISPLAY_MAX, i + 1, "字幕")?;
        }
        bytes.extend_from_slice(&crc32fast::hash(&bytes).to_le_bytes());
        Ok(bytes)
    }

    fn decode(bytes: &[u8]) -> ToolResult<Self> {
        if !(MIN_SIZE..=MAX_SIZE).contains(&bytes.len()) {
            return Err("配置文件长度不正确".into());
        }
        if &bytes[..4] != MAGIC {
            return Err("不是 CPCF 配置文件".into());
        }
        let (header_len, display_max, led_mode, volume_level, features) = match bytes[4] {
            VERSION_V1 => (
                HEADER_V1,
                DISPLAY_MAX_V1,
                LED_MODE_DEFAULT,
                VOLUME_DEFAULT,
                FEATURE_MASK,
            ),
            VERSION_V2 if bytes.len() >= HEADER_V2 + BODY_OVERHEAD => {
                (HEADER_V2, DISPLAY_MAX, bytes[10], bytes[11], bytes[12])
            }
            VERSION_V2 => return Err("CPCF V2 配置文件长度不正确".into()),
            _ => return Err("不支持的 CPCF 配置文件版本".into()),
        };
        let (body, crc) = bytes.split_at(bytes.len() - 4);
        if crc32fast::hash(body).to_le_bytes() != crc {
            return Err("配置文件 CRC32 校验失败".into());
        }
        let pir_enabled = match body[8] {
            0 => false,
            1 => true,
            _ => return Err("PIR 开关字段无效".into()),
        };
        let mut config = Self {
            device_id: body[5],
            voice_repeat: body[6],
            display_repeat: body[7],
            pir_enabled,
            pir_item: body[9],
            led_mode,
            volume_level,
            features,
            items: Vec::with_capacity(ITEMS),
        };
        config.validate()?;
        let mut tail = &body[header_len..];
        for n in 1..=ITEMS {
            config.items.push(Item {
                voice: read_text(&mut tail, VOICE_MAX, n, "语音")?,
                display: read_text(&mut tail, display_max, n, "字幕")?,
            });
        }
        if !tail.is_empty() {
            return Err("配置文件含有多余数据".into());
        }
        Ok(config)
    }
}

fn write_text(out: &mut Vec<u8>, text: &str, max: usize, n: usize, kind: &str) -> ToolResult<()> {
    let text = if text.trim().is_empty() {
        EMPTY_TEXT
    } else {
        text
    };
    let (encoded, _, has_errors) = GBK.encode(text);
    if has_errors {
        return Err(format!("第 {n} 条{kind}含有无法转换为 GBK 的字符"));
    }
    if encoded.len() > max {
        return Err(format!(
            "第 {n} 条{kind}超过 {max} 字节（转换成 GBK 后为 {} 字节）",
            encoded.len()
        ));
    }
    out.extend_from_slice(&(encoded.len() as u16).to_le_bytes());
    out.extend_from_slice(&encoded);
    Ok(())
}

fn read_text(tail: &mut &[u8], max: usize, n: usize, kind: &str) -> ToolResult<String> {
    let Some((len, rest)) = tail.split_first_chunk::<2>() else {
        return Err(format!("第 {n} 条{kind}缺少长度"));
    };
    let len = usize::from(u16::from_le_bytes(*len));
    if len > max || len > rest.len() {
        return Err(format!("第 {n} 条{kind}长度无效"));
    }
    let (text, rest) = rest.split_at(len);
    *tail = rest;
    GBK.decode_without_bom_handling_and_without_replacement(text)
        .map(|decoded| decoded.into_owned())
        .ok_or_else(|| format!("第 {n} 条{kind}含有无效 GBK 字节"))
}

fn read_file(path: &Path) -> ToolResult<Vec<u8>> {
    fs::read(path).map_err(|e| format!("无法读取 {}：{e}", path.display()))
}

fn write_file(path: &Path, data: &[u8], overwrite: bool) -> ToolResult<()> {
    OpenOptions::new()
        .write(true)
        .create_new(!overwrite)
        .create(overwrite)
        .truncate(overwrite)
        .open(path)
        .and_then(|mut file| file.write_all(data))
        .map_err(|e| format!("无法写入 {}：{e}", path.display()))?;
    println!("已生成 {}", path.display());
    Ok(())
}

fn to_json(config: &Config) -> ToolResult<String> {
    serde_json::to_string_pretty(config)
        .map(|mut json| {
            json.push('\n');
            json
        })
        .map_err(|e| e.to_string())
}

fn run(args: Vec<OsString>) -> ToolResult<()> {
    let flag = |i: usize| args.get(i).and_then(|s| s.to_str());
    let path = |i: usize| args.get(i).map(PathBuf::from);
    let usage = || "参数不正确，请用 --help 查看用法".to_owned();
    match flag(0) {
        None if args.is_empty() => println!("{HELP}"),
        Some("-h" | "--help") if args.len() == 1 => println!("{HELP}"),
        Some("init") if args.len() <= 2 => {
            let output = path(1).unwrap_or_else(|| "checkpoint.json".into());
            let config = Config {
                items: (0..ITEMS)
                    .map(|_| Item {
                        voice: EMPTY_TEXT.into(),
                        display: EMPTY_TEXT.into(),
                    })
                    .collect(),
                ..Config::default()
            };
            write_file(&output, to_json(&config)?.as_bytes(), false)?;
        }
        Some("show" | "decode") if (2..=3).contains(&args.len()) => {
            let input = path(1).ok_or_else(usage)?;
            let json = to_json(&Config::decode(&read_file(&input)?)?)?;
            if flag(0) == Some("show") {
                if args.len() != 2 {
                    return Err(usage());
                }
                print!("{json}");
            } else {
                let output = path(2).unwrap_or_else(|| input.with_extension("json"));
                write_file(&output, json.as_bytes(), false)?;
            }
        }
        Some("encode") if (2..=4).contains(&args.len()) => {
            let input = path(1).ok_or_else(usage)?;
            let (output, overwrite) = match args.len() {
                2 => (input.with_extension("cfg"), false),
                3 if flag(2) == Some("--force") => (input.with_extension("cfg"), true),
                3 => (path(2).ok_or_else(usage)?, false),
                4 if flag(2) != Some("--force") && flag(3) == Some("--force") => {
                    (path(2).ok_or_else(usage)?, true)
                }
                _ => return Err(usage()),
            };
            if output
                .extension()
                .and_then(|s| s.to_str())
                .is_none_or(|ext| !ext.eq_ignore_ascii_case("cfg"))
            {
                return Err("输出文件名必须以 .cfg 结尾".into());
            }
            if input
                .extension()
                .and_then(|s| s.to_str())
                .is_none_or(|ext| !ext.eq_ignore_ascii_case("json"))
            {
                return Err("输入文件名必须以 .json 结尾".into());
            }
            let json = read_file(&input)?;
            let json = json.strip_prefix(b"\xEF\xBB\xBF").unwrap_or(&json);
            let config: Config =
                serde_json::from_slice(json).map_err(|e| format!("JSON 格式有误：{e}"))?;
            write_file(&output, &config.encode()?, overwrite)?;
        }
        _ => return Err(usage()),
    }
    Ok(())
}

fn main() -> ExitCode {
    match run(std::env::args_os().skip(1).collect()) {
        Ok(()) => ExitCode::SUCCESS,
        Err(e) => {
            eprintln!("错误：{e}");
            ExitCode::FAILURE
        }
    }
}
