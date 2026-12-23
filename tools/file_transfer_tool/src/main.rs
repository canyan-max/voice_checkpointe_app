use std::{
    env,
    error::Error,
    fs::File,
    io::{self, Read, Seek, SeekFrom, Write},
    net::{TcpStream, ToSocketAddrs},
    path::Path,
    time::{Duration, Instant, SystemTime, UNIX_EPOCH},
};

const MAGIC: [u8; 2] = [0xa5, 0x5a];
const START: u8 = 1;
const READ: u8 = 2;
const DATA: u8 = 3;
const RESULT: u8 = 4;
const WAIT: u8 = 5;
const WAIT_AUDIO: u8 = 1;
const MP3_TITLE_MAX: usize = 32;
const HEADER: usize = 10;
const MAX_BLOCK: usize = 512;
const VCP2_HEADER: u32 = 112;
const MAX_IMAGE: u32 = 0x080f_f800 - 0x0800_8000;
const LINK_TIMEOUT: Duration = Duration::from_secs(60);

const HELP: &str = r#"文件传输工具：通过 4G 虚拟串口或 Wi-Fi TCP 发送固件或 MP3。

用法：
  file_transfer_tool.exe                         进入交互模式，默认波特率 9600
  file_transfer_tool.exe list                    列出可用串口
  file_transfer_tool.exe send <串口> <波特率> <文件路径>
  file_transfer_tool.exe import-mp3 <串口> <波特率> <编号-标题.mp3>
  file_transfer_tool.exe <send|import-mp3> --tcp <IP:端口> <文件路径>
  file_transfer_tool.exe --help                  显示帮助（也可以用 -h）

示例：
  .\file_transfer_tool.exe send COM15 9600 UPDATE.BIN
  .\file_transfer_tool.exe send COM15 9600 "D:/firmware files/UPDATE.BIN"
  .\file_transfer_tool.exe import-mp3 COM15 9600 "17-测试曲目.mp3"
  .\file_transfer_tool.exe import-mp3 --tcp 192.168.4.1:8080 "17-测试曲目.mp3"

send 使用 firmware_packer 签名生成的 VCP2 APP 镜像。
import-mp3 校验接收内容及 QSPI 回读后发布到曲库；板上同编号曲目会被替换。
开始前请关闭占用同一串口或 Wi-Fi 业务端口的客户端。进度到 100% 后，仍需等板端返回结果。"#;

type AnyResult<T> = Result<T, Box<dyn Error>>;

trait TransferLink: Read + Write {}
impl<T: Read + Write> TransferLink for T {}

enum Endpoint<'a> {
    Serial(&'a str, u32),
    Tcp(&'a str),
}

fn open_tcp(address: &str) -> io::Result<TcpStream> {
    // The board's address is normally a literal IPv4 address; accept DNS names too.
    let mut last_err = io::Error::new(io::ErrorKind::InvalidInput, "no TCP address");
    for peer in address.to_socket_addrs()? {
        match TcpStream::connect_timeout(&peer, Duration::from_secs(5)) {
            Ok(link) => {
                link.set_read_timeout(Some(Duration::from_millis(100)))?;
                link.set_write_timeout(Some(Duration::from_secs(5)))?;
                link.set_nodelay(true)?;
                return Ok(link);
            }
            Err(err) => last_err = err,
        }
    }
    Err(last_err)
}

#[derive(Clone, Copy)]
enum TransferKind<'a> {
    Firmware,
    Mp3 { id: u32, title: &'a str, crc: u32 },
}

impl TransferKind<'_> {
    fn start_payload(self, total: u32) -> Vec<u8> {
        let mut payload = vec![match self {
            Self::Firmware => 1,
            Self::Mp3 { .. } => 3,
        }];
        payload.extend(total.to_le_bytes());
        if let Self::Mp3 { id, title, crc, .. } = self {
            payload.extend(id.to_le_bytes());
            payload.extend(crc.to_le_bytes());
            payload.extend(title.as_bytes());
        }
        payload
    }
}

fn crc16(bytes: &[u8]) -> u16 {
    let mut crc = 0xffffu16;
    for &byte in bytes {
        crc ^= u16::from(byte);
        for _ in 0..8 {
            crc = if crc & 1 != 0 {
                (crc >> 1) ^ 0xa001
            } else {
                crc >> 1
            };
        }
    }
    crc
}

fn frame(command: u8, session: u32, payload: &[u8]) -> Vec<u8> {
    let mut out = Vec::with_capacity(HEADER + payload.len() + 2);
    out.extend(MAGIC);
    out.extend([1, command]);
    out.extend(session.to_le_bytes());
    out.extend((payload.len() as u16).to_le_bytes());
    out.extend(payload);
    out.extend(crc16(&out[2..]).to_le_bytes());
    out
}

#[derive(Default)]
struct Decoder {
    pending: Vec<u8>,
}

impl Decoder {
    fn next(&mut self) -> Option<(u8, u32, Vec<u8>)> {
        loop {
            let Some(start) = self.pending.windows(2).position(|pair| pair == MAGIC) else {
                let trailing = self.pending.last() == Some(&MAGIC[0]);
                self.pending.clear();
                if trailing {
                    self.pending.push(MAGIC[0]);
                }
                return None;
            };
            self.pending.drain(..start);
            if self.pending.len() < HEADER {
                return None;
            }
            let command = self.pending[3];
            let session = le32(&self.pending[4..8]);
            let size = u16::from_le_bytes([self.pending[8], self.pending[9]]) as usize;
            if self.pending[2] != 1
                || session == 0
                || !matches!((command, size), (READ, 6) | (RESULT | WAIT, 1))
            {
                self.pending.drain(..1);
                continue;
            }
            let end = HEADER + size;
            if self.pending.len() < end + 2 {
                return None;
            }
            let received = u16::from_le_bytes([self.pending[end], self.pending[end + 1]]);
            if received != crc16(&self.pending[2..end]) {
                self.pending.drain(..1);
                continue;
            }
            let payload = self.pending[HEADER..end].to_vec();
            self.pending.drain(..end + 2);
            return Some((command, session, payload));
        }
    }
}

fn le32(bytes: &[u8]) -> u32 {
    u32::from_le_bytes(bytes[..4].try_into().expect("four-byte field"))
}

fn inspect_vcp2(file: &mut File) -> AnyResult<(u32, u32)> {
    let total = file.metadata()?.len();
    if !(u64::from(VCP2_HEADER + 10)..=u64::from(VCP2_HEADER + MAX_IMAGE)).contains(&total) {
        return Err("firmware file size is out of range".into());
    }
    let mut header = [0u8; VCP2_HEADER as usize];
    file.read_exact(&mut header)?;
    if &header[..4] != b"VCP2"
        || le32(&header[8..12]) != 1
        || u64::from(le32(&header[12..16])) + u64::from(VCP2_HEADER) != total
    {
        return Err("select a signed VCP2 APP UPDATE.BIN made by firmware_packer".into());
    }
    Ok((total as u32, le32(&header[4..8])))
}

fn mp3_name(path: &Path) -> AnyResult<(u32, &str)> {
    let (id, title) = path
        .file_stem()
        .and_then(|name| name.to_str())
        .and_then(|name| name.split_once('-'))
        .ok_or("MP3 filename must be 编号-标题.mp3")?;
    if !path
        .extension()
        .and_then(|ext| ext.to_str())
        .is_some_and(|ext| ext.eq_ignore_ascii_case("mp3"))
        || !id.bytes().all(|byte| byte.is_ascii_digit())
    {
        return Err("MP3 filename must be 编号-标题.mp3".into());
    }
    let id = id
        .parse::<u32>()
        .map_err(|_| "MP3 track ID must be a nonzero uint32")?;
    if id == 0 {
        return Err("MP3 track ID must be a nonzero uint32".into());
    }
    if !(1..=MP3_TITLE_MAX).contains(&title.len()) || title.bytes().any(|b| b.is_ascii_control()) {
        return Err("MP3 title must be 1–32 UTF-8 bytes without ASCII control characters".into());
    }
    Ok((id, title))
}

fn file_crc32(file: &mut impl Read) -> io::Result<u32> {
    let mut crc = u32::MAX;
    let mut buffer = [0u8; 8192];
    loop {
        let n = file.read(&mut buffer)?;
        if n == 0 {
            return Ok(!crc);
        }
        for &byte in &buffer[..n] {
            crc ^= u32::from(byte);
            for _ in 0..8 {
                crc = (crc >> 1) ^ if crc & 1 != 0 { 0xedb8_8320 } else { 0 };
            }
        }
    }
}

fn reply_data(file: &mut (impl Read + Seek), payload: &[u8], total: u32) -> io::Result<Vec<u8>> {
    let offset = le32(payload);
    let len = u16::from_le_bytes([payload[4], payload[5]]) as usize;
    if len == 0 || len > MAX_BLOCK || offset >= total || len as u32 > total - offset {
        return Err(io::Error::new(
            io::ErrorKind::InvalidData,
            "device requested bytes outside the file",
        ));
    }
    let mut response = vec![0u8; 4 + len];
    response[..4].copy_from_slice(&offset.to_le_bytes());
    file.seek(SeekFrom::Start(u64::from(offset)))?;
    file.read_exact(&mut response[4..])?;
    Ok(response)
}

fn transfer(
    link: &mut (impl Read + Write + ?Sized),
    file: &mut (impl Read + Seek),
    total: u32,
    session: u32,
    kind: TransferKind<'_>,
    progress: &mut dyn FnMut(u32, u32),
) -> AnyResult<()> {
    link.write_all(&frame(START, session, &kind.start_payload(total)))?;
    let mut decoder = Decoder::default();
    let mut chunk = [0u8; 256];
    let mut started = false;
    let mut last_reply = Instant::now();
    let mut highest = 0u32;
    let mut retries = 0u32;
    let mut waiting_for_audio = false;
    loop {
        match link.read(&mut chunk) {
            Ok(0) => return Err("connection closed before a final result".into()),
            Ok(n) => decoder.pending.extend_from_slice(&chunk[..n]),
            Err(err)
                if matches!(
                    err.kind(),
                    io::ErrorKind::TimedOut
                        | io::ErrorKind::Interrupted
                        | io::ErrorKind::WouldBlock
                ) => {}
            Err(err) => return Err(err.into()),
        }
        while let Some((command, id, payload)) = decoder.next() {
            if id != session {
                continue;
            }
            last_reply = Instant::now();
            if command == WAIT {
                if payload[0] == WAIT_AUDIO && !waiting_for_audio {
                    println!("Device is waiting for QSPI audio playback before erasing Flash.");
                    waiting_for_audio = true;
                }
                continue;
            }
            if command == READ {
                if waiting_for_audio {
                    println!("Device resumed file transfer.");
                    waiting_for_audio = false;
                }
                started = true;
                let response = reply_data(file, &payload, total)?;
                let offset = le32(&response);
                if offset > highest {
                    return Err("device skipped part of the file".into());
                }
                link.write_all(&frame(DATA, session, &response))?;
                let end = offset + (response.len() - 4) as u32;
                if end > highest {
                    highest = end;
                    progress(highest, retries);
                } else {
                    retries += 1;
                }
            } else {
                return check_result(kind, &payload, highest == total);
            }
        }
        if last_reply.elapsed() >= LINK_TIMEOUT {
            let stage = if started {
                "during transfer or verification"
            } else {
                "waiting for first READ"
            };
            return Err(format!(
                "no device response for {} s ({stage})",
                LINK_TIMEOUT.as_secs()
            )
            .into());
        }
    }
}

fn check_result(kind: TransferKind<'_>, payload: &[u8], all_sent: bool) -> AnyResult<()> {
    match (kind, payload) {
        (_, [0]) => {
            if all_sent {
                Ok(())
            } else {
                Err("device reported completion before requesting the entire file".into())
            }
        }
        (_, [1]) => Err("device busy".into()),
        (_, [2]) => Err("unsupported file type or size".into()),
        (_, [3]) => Err("device timed out waiting for a block".into()),
        (TransferKind::Firmware, [4]) => {
            Err("device rejected the firmware or its signature/digest".into())
        }
        (TransferKind::Mp3 { .. }, [4]) => {
            Err("device rejected the MP3 parameters or file CRC32".into())
        }
        (TransferKind::Firmware, [5]) => Err("device could not stage the file in Flash".into()),
        (TransferKind::Mp3 { .. }, [5]) => Err("device failed MP3 storage operation".into()),
        (TransferKind::Mp3 { .. }, [6]) => {
            Err("not enough QSPI space or the track catalog is full".into())
        }
        _ => Err(format!("unexpected device result for this transfer: {payload:02X?}").into()),
    }
}

fn list_ports() -> AnyResult<()> {
    let ports = serialport::available_ports()?;
    if ports.is_empty() {
        println!("No serial ports found.");
    }
    for port in ports {
        println!("{}", port.port_name);
    }
    Ok(())
}

fn prompt(label: &str) -> AnyResult<String> {
    print!("{label}");
    io::stdout().flush()?;
    let mut value = String::new();
    io::stdin().read_line(&mut value)?;
    Ok(value.trim().trim_matches('"').to_owned())
}

fn send(endpoint: Endpoint<'_>, path: &Path, import_mp3: bool) -> AnyResult<()> {
    if matches!(&endpoint, Endpoint::Serial(_, 0)) {
        return Err("baud must be positive".into());
    }
    let mut file = File::open(path)?;
    let (total, kind, description) = if import_mp3 {
        let (id, title) = mp3_name(path)?;
        let total = u32::try_from(file.metadata()?.len()).map_err(|_| "MP3 file is too large")?;
        if total == 0 {
            return Err("MP3 file is empty".into());
        }
        let crc = file_crc32(&mut file)?;
        (
            total,
            TransferKind::Mp3 { id, title, crc },
            format!("MP3 import id={id} title={title}"),
        )
    } else {
        let (total, version) = inspect_vcp2(&mut file)?;
        (
            total,
            TransferKind::Firmware,
            format!(
                "VCP2 {}.{}.{}",
                version >> 16,
                (version >> 8) & 255,
                version & 255
            ),
        )
    };
    let (mut link, label): (Box<dyn TransferLink>, String) = match endpoint {
        Endpoint::Serial(port, baud) => (
            Box::new(
                serialport::new(port, baud)
                    .timeout(Duration::from_millis(100))
                    .open()?,
            ),
            format!("{port} @ {baud}"),
        ),
        Endpoint::Tcp(address) => (Box::new(open_tcp(address)?), format!("TCP {address}")),
    };
    let session = (SystemTime::now().duration_since(UNIX_EPOCH)?.as_nanos() as u32) | 1;
    println!(
        "{label}: {} ({total} bytes), {description}; session {session:08X}",
        path.display()
    );
    let began = Instant::now();
    let mut last_print = began;
    transfer(
        &mut *link,
        &mut file,
        total,
        session,
        kind,
        &mut |sent, retries| {
            if sent == total || last_print.elapsed() >= Duration::from_secs(1) {
                println!(
                    "Sent {sent}/{total} bytes ({}%), repeated requests: {retries}",
                    u64::from(sent) * 100 / u64::from(total)
                );
                last_print = Instant::now();
            }
        },
    )?;
    let elapsed = began.elapsed().as_secs_f64();
    match kind {
        TransferKind::Firmware => println!(
            "Device verified and staged the file in {elapsed:.1} s; check its version after restart."
        ),
        TransferKind::Mp3 { id, crc, .. } => {
            println!("MP3 imported: id={id}, {total} bytes, CRC32={crc:08X}, {elapsed:.1} s.")
        }
    }
    Ok(())
}

fn run(args: &[String]) -> AnyResult<()> {
    match args {
        [] => {
            list_ports()?;
            let port = prompt("Serial port (e.g. COM14): ")?;
            let baud = prompt("Virtual serial port baud rate [9600]: ")?;
            let path = prompt("Path to signed UPDATE.BIN: ")?;
            send(
                Endpoint::Serial(&port, if baud.is_empty() { 9600 } else { baud.parse()? }),
                Path::new(&path),
                false,
            )
        }
        [cmd] if cmd == "list" => list_ports(),
        [cmd, link, parameter, path] if matches!(cmd.as_str(), "send" | "import-mp3") => {
            let endpoint = if link == "--tcp" {
                Endpoint::Tcp(parameter)
            } else {
                Endpoint::Serial(link, parameter.parse()?)
            };
            send(endpoint, Path::new(path), cmd == "import-mp3")
        }
        [cmd] if cmd == "--help" || cmd == "-h" => {
            println!("{HELP}");
            Ok(())
        }
        _ => Err("参数不正确，请用 --help 查看用法".into()),
    }
}

fn main() -> std::process::ExitCode {
    let args: Vec<_> = env::args().skip(1).collect();
    let result = run(&args);
    if let Err(ref err) = result {
        eprintln!("Error: {err}");
    }
    if args.is_empty() {
        let _ = prompt("Press Enter to exit...");
    }
    if result.is_ok() {
        std::process::ExitCode::SUCCESS
    } else {
        std::process::ExitCode::FAILURE
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::io::Cursor;

    struct ScriptedLink {
        rx: Cursor<Vec<u8>>,
        tx: Vec<u8>,
    }
    impl Read for ScriptedLink {
        fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
            let n = buf.len().min(5);
            self.rx.read(&mut buf[..n])
        }
    }
    impl Write for ScriptedLink {
        fn write(&mut self, buf: &[u8]) -> io::Result<usize> {
            self.tx.write(buf)
        }
        fn flush(&mut self) -> io::Result<()> {
            Ok(())
        }
    }
    fn request(session: u32, offset: u32, size: u16) -> Vec<u8> {
        let mut payload = offset.to_le_bytes().to_vec();
        payload.extend(size.to_le_bytes());
        frame(READ, session, &payload)
    }

    #[test]
    fn transfers_fragmented_stream_and_repeats_requested_block() {
        assert_eq!(crc16(b"123456789"), 0x4b37);
        let bytes: Vec<_> = (0..629).map(|i| i as u8).collect();
        let mut rx = b"\r\n+STATUS: 1, CONNECTED\r\n".to_vec();
        let mut bad = request(9, 0, 112);
        *bad.last_mut().unwrap() ^= 1;
        rx.extend(bad);
        rx.extend(request(7, 0, 112));
        rx.extend(request(9, 0, 112));
        rx.extend(frame(WAIT, 9, &[WAIT_AUDIO]));
        rx.extend(frame(WAIT, 9, &[WAIT_AUDIO]));
        rx.extend(request(9, 112, 512));
        rx.extend(request(9, 112, 512));
        rx.extend(request(9, 624, 5));
        rx.extend(frame(RESULT, 9, &[0]));
        let mut link = ScriptedLink {
            rx: Cursor::new(rx),
            tx: vec![],
        };
        transfer(
            &mut link,
            &mut Cursor::new(&bytes),
            629,
            9,
            TransferKind::Firmware,
            &mut |_, _| {},
        )
        .unwrap();
        let mut expected = frame(START, 9, &[1, 0x75, 2, 0, 0]);
        for (offset, len) in [(0u32, 112usize), (112, 512), (112, 512), (624, 5)] {
            let mut payload = offset.to_le_bytes().to_vec();
            payload.extend(&bytes[offset as usize..offset as usize + len]);
            expected.extend(frame(DATA, 9, &payload));
        }
        assert_eq!(link.tx, expected);
    }

    #[test]
    fn mp3_import_sends_title_and_crc_then_waits_for_publish_ack() {
        let bytes = b"123456789";
        let crc = file_crc32(&mut Cursor::new(bytes)).unwrap();
        assert_eq!(crc, 0xcbf4_3926);
        let (id, title) = mp3_name(Path::new("17-测试.MP3")).unwrap();
        let kind = TransferKind::Mp3 { id, title, crc };
        assert!(mp3_name(Path::new("0-BB.mp3")).is_err());
        assert!(mp3_name(Path::new("1-.mp3")).is_err());
        assert!(mp3_name(Path::new("1-一二三四五六七八九十零.mp3")).is_err());

        let mut rx = request(9, 0, 9);
        rx.extend(request(9, 0, 9));
        rx.extend(frame(RESULT, 9, &[0]));
        let mut link = ScriptedLink {
            rx: Cursor::new(rx),
            tx: vec![],
        };
        transfer(
            &mut link,
            &mut Cursor::new(bytes),
            9,
            9,
            kind,
            &mut |_, _| {},
        )
        .unwrap();
        let mut expected = frame(
            START,
            9,
            b"\x03\x09\x00\x00\x00\x11\x00\x00\x00\x26\x39\xf4\xcb\xe6\xb5\x8b\xe8\xaf\x95",
        );
        let data = frame(DATA, 9, b"\x00\x00\x00\x00123456789");
        expected.extend(&data);
        expected.extend(&data);
        assert_eq!(link.tx, expected);

        assert!(check_result(kind, &[0], false).is_err());
    }

    #[test]
    fn rejects_out_of_bounds_reads_and_failed_result() {
        let mut link = ScriptedLink {
            rx: Cursor::new(request(9, 12, 10)),
            tx: vec![],
        };
        let mut file = Cursor::new(vec![0u8; 19]);
        assert!(
            transfer(
                &mut link,
                &mut file,
                19,
                9,
                TransferKind::Firmware,
                &mut |_, _| {}
            )
            .unwrap_err()
            .to_string()
            .contains("outside")
        );
        link.rx = Cursor::new(frame(RESULT, 9, &[4]));
        assert!(
            transfer(
                &mut link,
                &mut file,
                19,
                9,
                TransferKind::Firmware,
                &mut |_, _| {}
            )
            .unwrap_err()
            .to_string()
            .contains("rejected")
        );
    }
}
