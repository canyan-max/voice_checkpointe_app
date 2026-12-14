use std::{
    env,
    error::Error,
    fs::File,
    io::{self, Read, Seek, SeekFrom, Write},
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
const HEADER: usize = 10;
const MAX_BLOCK: usize = 512;
const VCP2_HEADER: u32 = 112;
const MAX_IMAGE: u32 = 0x080f_f800 - 0x0800_8000;
const LINK_TIMEOUT: Duration = Duration::from_secs(60);

const HELP: &str = r#"文件传输串口工具：通过平台虚拟串口发送签名固件。

用法：
  file_transfer_tool.exe                         进入交互模式，默认波特率 9600
  file_transfer_tool.exe list                    列出可用串口
  file_transfer_tool.exe send <串口> <波特率> <文件路径>
  file_transfer_tool.exe --help                  显示帮助（也可以用 -h）

示例：
  .\file_transfer_tool.exe send COM15 9600 UPDATE.BIN
  .\file_transfer_tool.exe send COM15 9600 "D:/firmware files/UPDATE.BIN"

文件须由 firmware_packer 签名生成（VCP2 APP 镜像）。
开始前请暂停占用同一串口的轮询。进度到 100% 后，仍需等板端返回验包成功。"#;

type AnyResult<T> = Result<T, Box<dyn Error>>;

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
    progress: &mut dyn FnMut(u32, u32),
) -> AnyResult<()> {
    let mut start = [1u8; 5];
    start[1..].copy_from_slice(&total.to_le_bytes());
    link.write_all(&frame(START, session, &start))?;
    let mut decoder = Decoder::default();
    let mut chunk = [0u8; 256];
    let mut started = false;
    let mut last_reply = Instant::now();
    let mut highest = 0u32;
    let mut retries = 0u32;
    let mut waiting_for_audio = false;
    loop {
        match link.read(&mut chunk) {
            Ok(0) => return Err("serial connection closed before a final result".into()),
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
                return match payload[0] {
                    0 if highest == total => Ok(()),
                    0 => Err("device reported completion before requesting the entire file".into()),
                    1 => Err("device busy".into()),
                    2 => Err("unsupported file type or size".into()),
                    3 => Err("device timed out waiting for a block".into()),
                    4 => Err("device rejected the firmware or its signature/digest".into()),
                    5 => Err("device could not stage the file in Flash".into()),
                    code => Err(format!("unknown device result: {code}").into()),
                };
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

fn send(port: &str, baud: u32, path: &Path) -> AnyResult<()> {
    if baud == 0 {
        return Err("baud must be positive".into());
    }
    let mut file = File::open(path)?;
    let (total, version) = inspect_vcp2(&mut file)?;
    let mut link = serialport::new(port, baud)
        .timeout(Duration::from_millis(100))
        .open()?;
    let session = (SystemTime::now().duration_since(UNIX_EPOCH)?.as_nanos() as u32) | 1;
    println!(
        "{port} @ {baud}: {} ({} bytes), VCP2 {}.{}.{}; session {session:08X}",
        path.display(),
        total,
        version >> 16,
        (version >> 8) & 255,
        version & 255
    );
    let began = Instant::now();
    let mut last_print = began;
    transfer(
        &mut *link,
        &mut file,
        total,
        session,
        &mut |sent, retries| {
            if sent == total || last_print.elapsed() >= Duration::from_secs(1) {
                println!(
                    "Sent {sent}/{total} bytes ({}%), repeated requests: {retries}",
                    sent * 100 / total
                );
                last_print = Instant::now();
            }
        },
    )?;
    println!(
        "Device verified and staged the file in {:.1} s; check its version after restart.",
        began.elapsed().as_secs_f64()
    );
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
                &port,
                if baud.is_empty() { 9600 } else { baud.parse()? },
                Path::new(&path),
            )
        }
        [cmd] if cmd == "list" => list_ports(),
        [cmd, port, baud, path] if cmd == "send" => send(port, baud.parse()?, Path::new(path)),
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
        transfer(&mut link, &mut Cursor::new(&bytes), 629, 9, &mut |_, _| {}).unwrap();
        let mut expected = frame(START, 9, &[1, 0x75, 2, 0, 0]);
        for (offset, len) in [(0u32, 112usize), (112, 512), (112, 512), (624, 5)] {
            let mut payload = offset.to_le_bytes().to_vec();
            payload.extend(&bytes[offset as usize..offset as usize + len]);
            expected.extend(frame(DATA, 9, &payload));
        }
        assert_eq!(link.tx, expected);
    }

    #[test]
    fn rejects_out_of_bounds_reads_and_failed_result() {
        let mut link = ScriptedLink {
            rx: Cursor::new(request(9, 12, 10)),
            tx: vec![],
        };
        let mut file = Cursor::new(vec![0u8; 19]);
        assert!(
            transfer(&mut link, &mut file, 19, 9, &mut |_, _| {})
                .unwrap_err()
                .to_string()
                .contains("outside")
        );
        link.rx = Cursor::new(frame(RESULT, 9, &[4]));
        assert!(
            transfer(&mut link, &mut file, 19, 9, &mut |_, _| {})
                .unwrap_err()
                .to_string()
                .contains("rejected")
        );
    }
}
