use std::error::Error;
use std::io::{self, BufRead, Write};
use std::time::{Duration, Instant};

use serialport::SerialPort;

const MAGIC: &[u8; 3] = b"MP3";
const HEADER_SIZE: usize = 6;
const DEFAULT_BAUD: u32 = 9_600;
const HIGH_BAUD: u32 = 115_200;
const PAYLOAD_MAX: usize = 40;
const WAIT: Duration = Duration::from_secs(2);

const LIST: u8 = 1;
const STATUS: u8 = 2;
const PLAY: u8 = 3;
const STOP: u8 = 4;
const DELETE: u8 = 5;
const DELETE_ALL: u8 = 6;
const RESPONSE: u8 = 0x80;
const DEFAULT_BOARD_ID: u8 = 0x02;

const COMMANDS: &str =
    "Commands: list | status | play <track> | loop <track> | sequence | stop | delete <track|all>";
const HELP: &str = "Usage: mp3_control_tool (select a port and baud rate interactively)\n\
    Usage: mp3_control_tool [--baud <rate>] <COM port> <board ID> [command]\n\
    Example: mp3_control_tool --baud 115200 COM14 0x06 list\n\
    Baud rates: 9600 (default), 115200. Serial format: 8N1.\n\
    The board ID is decimal or 0x-prefixed hexadecimal.";

type AnyResult<T> = Result<T, Box<dyn Error>>;

fn crc16(data: &[u8]) -> u16 {
    let mut crc = 0xffffu16;
    for &byte in data {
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

fn frame(id: u8, command: u8, payload: &[u8]) -> Vec<u8> {
    let mut frame = MAGIC.to_vec();
    frame.extend_from_slice(&[id, command, payload.len() as u8]);
    frame.extend_from_slice(payload);
    frame.extend_from_slice(&crc16(&frame[3..]).to_le_bytes());
    frame
}

fn find_reply(pending: &mut Vec<u8>, id: u8, command: u8) -> Option<Vec<u8>> {
    loop {
        let Some(start) = pending.windows(MAGIC.len()).position(|part| part == MAGIC) else {
            // Keep a possible partial magic across reads.
            if pending.len() > 2 {
                pending.drain(..pending.len() - 2);
            }
            return None;
        };
        pending.drain(..start);
        if pending.len() < HEADER_SIZE {
            return None;
        }
        let size = usize::from(pending[5]);
        if size > PAYLOAD_MAX {
            pending.drain(..1);
            continue;
        }
        let tail = HEADER_SIZE + size;
        if pending.len() < tail + 2 {
            return None;
        }
        let received = u16::from_le_bytes([pending[tail], pending[tail + 1]]);
        if received != crc16(&pending[3..tail]) {
            pending.drain(..1);
            continue;
        }
        if pending[3..5] == [id, command | RESPONSE] {
            let payload = pending[HEADER_SIZE..tail].to_vec();
            pending.drain(..tail + 2);
            return Some(payload);
        }
        pending.drain(..tail + 2);
    }
}

fn exchange(port: &mut dyn SerialPort, id: u8, command: u8, payload: &[u8]) -> AnyResult<Vec<u8>> {
    port.write_all(&frame(id, command, payload))?;
    port.flush()?;
    let deadline = Instant::now() + WAIT;
    let mut pending = Vec::new();
    let mut chunk = [0; 64];
    while Instant::now() < deadline {
        match port.read(&mut chunk) {
            Ok(count) => pending.extend_from_slice(&chunk[..count]),
            Err(e)
                if matches!(
                    e.kind(),
                    io::ErrorKind::TimedOut | io::ErrorKind::Interrupted
                ) => {}
            Err(e) => return Err(e.into()),
        }
        if let Some(reply) = find_reply(&mut pending, id, command) {
            let (result, data) = reply.split_first().ok_or("Missing result byte")?;
            return match result {
                0 => Ok(data.to_vec()),
                1 => Err("Board rejected the command or its parameters".into()),
                2 => Err(
                    "Board is busy; stop playback and wait for idle, or retry after import".into(),
                ),
                3 => Err("Track not found, or the catalog is empty".into()),
                4 => Err("Board could not complete the request".into()),
                other => Err(format!("Unknown result code: {other}").into()),
            };
        }
    }
    Err(format!(
        "No valid reply from board {id:#04x} within {} s",
        WAIT.as_secs()
    )
    .into())
}

fn append_catalog_page(
    data: &[u8],
    tracks: &mut Vec<(u32, String)>,
    expected_total: Option<usize>,
) -> AnyResult<usize> {
    let [total, count, entries @ ..] = data else {
        return Err("Truncated catalog page".into());
    };
    let mut entries = entries;
    let (total, count) = (usize::from(*total), usize::from(*count));
    if count > 7
        || total > 128
        || tracks.len() + count > total
        || (count == 0 && tracks.len() != total)
        || expected_total.is_some_and(|old| old != total)
    {
        return Err("Invalid catalog page or catalog changed; run list again".into());
    }
    for _ in 0..count {
        let [a, b, c, d, size, rest @ ..] = entries else {
            return Err("Truncated catalog entry".into());
        };
        let track = u32::from_le_bytes([*a, *b, *c, *d]);
        if track == 0 || tracks.last().is_some_and(|(last, _)| *last >= track) {
            return Err("Catalog changed or contains an invalid track ID".into());
        }
        let size = usize::from(*size);
        if size > 32 || size > rest.len() {
            return Err("Invalid track title length".into());
        }
        let (title, remaining) = rest.split_at(size);
        let title = std::str::from_utf8(title)?;
        tracks.push((track, title.chars().filter(|ch| !ch.is_control()).collect()));
        entries = remaining;
    }
    if !entries.is_empty() {
        return Err("Unexpected bytes at the end of the catalog page".into());
    }
    Ok(total)
}

fn list(port: &mut dyn SerialPort, id: u8) -> AnyResult<()> {
    let mut tracks = Vec::new();
    let mut expected_total = None;
    loop {
        let data = exchange(port, id, LIST, &[u8::try_from(tracks.len())?])?;
        let total = append_catalog_page(&data, &mut tracks, expected_total)?;
        expected_total = Some(total);
        if tracks.len() == total {
            println!("Tracks ({total}):");
            for (track, title) in tracks {
                if title.is_empty() {
                    println!("  {track}");
                } else {
                    println!("  {track}  {title}");
                }
            }
            return Ok(());
        }
    }
}

fn show_status(data: &[u8]) -> AnyResult<()> {
    let [state, mode, track @ ..] = data else {
        return Err("Truncated status reply".into());
    };
    let track = u32::from_le_bytes(track.try_into()?);
    let state = match state {
        0 => "idle",
        1 => "preparing",
        2 => "playing",
        3 => "stopping",
        4 => "unavailable",
        _ => return Err("Unknown player state".into()),
    };
    let mode = match mode {
        0 => "none",
        1 => "single",
        2 => "loop",
        3 => "sequence",
        _ => return Err("Unknown playback mode".into()),
    };
    println!(
        "State: {state}, mode: {mode}, track: {}",
        if track == 0 {
            "-".into()
        } else {
            track.to_string()
        }
    );
    Ok(())
}

fn board_id(text: &str) -> AnyResult<u8> {
    let id = match text.strip_prefix("0x").or_else(|| text.strip_prefix("0X")) {
        Some(hex) => u8::from_str_radix(hex, 16)?,
        None => text.parse::<u8>()?,
    };
    if id == 0xff {
        return Err("Use the board's individual ID, not 0xff".into());
    }
    Ok(id)
}

fn parse_command(args: &[&str]) -> AnyResult<(u8, Vec<u8>)> {
    let mut payload = Vec::new();
    let command = match args {
        ["list"] => LIST,
        ["status"] => STATUS,
        ["stop"] => STOP,
        ["delete" | "delet", "all"] => DELETE_ALL,
        ["delete" | "delet", track] => {
            let track = track.parse::<u32>()?;
            if track == 0 {
                return Err("Track ID must be nonzero; use delete all to clear the library".into());
            }
            payload.extend_from_slice(&track.to_le_bytes());
            DELETE
        }
        ["sequence"] => {
            payload.extend_from_slice(&[3, 0, 0, 0, 0]);
            PLAY
        }
        [action @ ("play" | "loop"), track] => {
            let track = track.parse::<u32>()?;
            if track == 0 {
                return Err("Track ID must be nonzero".into());
            }
            payload.push(if *action == "play" { 1 } else { 2 });
            payload.extend_from_slice(&track.to_le_bytes());
            PLAY
        }
        _ => return Err(COMMANDS.into()),
    };
    Ok((command, payload))
}

fn open_port(name: &str, baud: u32) -> AnyResult<Box<dyn SerialPort>> {
    Ok(serialport::new(name, baud)
        .timeout(Duration::from_millis(50))
        .open()?)
}

fn execute_command(
    port: &mut dyn SerialPort,
    id: u8,
    command: u8,
    payload: &[u8],
) -> AnyResult<()> {
    port.clear(serialport::ClearBuffer::Input)?;
    if command == LIST {
        return list(port, id);
    }
    let data = exchange(port, id, command, payload)?;
    match command {
        STATUS => show_status(&data),
        _ if !data.is_empty() => Err("Unexpected command reply payload".into()),
        DELETE | DELETE_ALL => {
            println!("Deletion queued. Use list to check the catalog after deletion.");
            Ok(())
        }
        _ => {
            println!("Request accepted. Use status to confirm the player state.");
            Ok(())
        }
    }
}

fn prompt(input: &mut impl BufRead, label: &str) -> io::Result<Option<String>> {
    print!("{label}");
    io::stdout().flush()?;
    let mut line = String::new();
    if input.read_line(&mut line)? == 0 {
        return Ok(None);
    }
    Ok(Some(line.trim().to_owned()))
}

fn parse_baud(text: &str) -> AnyResult<u32> {
    match text {
        "9600" => Ok(DEFAULT_BAUD),
        "115200" => Ok(HIGH_BAUD),
        _ => Err("Baud rate must be 9600 or 115200".into()),
    }
}

fn select_baud(input: &mut impl BufRead) -> io::Result<Option<u32>> {
    loop {
        match prompt(
            input,
            "Baud rate: 1. 9600 (default), 2. 115200 (q = quit): ",
        )?
        .as_deref()
        {
            None | Some("q" | "quit" | "exit") => return Ok(None),
            Some("" | "1") => return Ok(Some(DEFAULT_BAUD)),
            Some("2") => return Ok(Some(HIGH_BAUD)),
            Some(text) => match parse_baud(text) {
                Ok(baud) => return Ok(Some(baud)),
                Err(err) => eprintln!("{err}"),
            },
        }
    }
}

fn select_port(
    input: &mut impl BufRead,
    baud: Option<u32>,
) -> AnyResult<Option<(String, u32, Box<dyn SerialPort>)>> {
    loop {
        let mut ports = serialport::available_ports().unwrap_or_else(|err| {
            eprintln!("Could not list serial ports: {err}");
            Vec::new()
        });
        ports.sort_unstable_by(|a, b| a.port_name.cmp(&b.port_name));
        println!("Serial ports:");
        if ports.is_empty() {
            println!("  No ports found.");
        }
        for (index, info) in ports.iter().enumerate() {
            println!("  {}. {}", index + 1, info.port_name);
        }
        let Some(choice) = prompt(input, "Number or port name (r = rescan, q = quit): ")? else {
            return Ok(None);
        };
        let name = match choice.as_str() {
            "q" | "quit" | "exit" => return Ok(None),
            "" | "r" => continue,
            _ => match choice.parse::<usize>() {
                Ok(number) if (1..=ports.len()).contains(&number) => &ports[number - 1].port_name,
                Ok(_) => {
                    eprintln!("Choose a port number from the list.");
                    continue;
                }
                Err(_) => &choice,
            },
        };
        let baud = match baud {
            Some(baud) => baud,
            None => match select_baud(input)? {
                Some(baud) => baud,
                None => return Ok(None),
            },
        };
        match open_port(name, baud) {
            Ok(port) => return Ok(Some((name.to_owned(), baud, port))),
            Err(err) => eprintln!("Could not open {name} @ {baud}: {err}"),
        }
    }
}

fn select_board(input: &mut impl BufRead) -> AnyResult<Option<u8>> {
    loop {
        let label = format!("Board ID [{DEFAULT_BOARD_ID:#04x}] (e.g. 0x06, q = quit): ");
        match prompt(input, &label)?.as_deref() {
            None | Some("q" | "quit" | "exit") => return Ok(None),
            Some("") => return Ok(Some(DEFAULT_BOARD_ID)),
            Some(text) => match board_id(text) {
                Ok(id) => return Ok(Some(id)),
                Err(err) => eprintln!("Invalid board ID: {err}"),
            },
        }
    }
}

fn command_prompt(
    input: &mut impl BufRead,
    port: &mut dyn SerialPort,
    name: &str,
    id: u8,
    baud: u32,
) -> AnyResult<()> {
    println!("Connected: {name} @ {baud} 8N1, board {id:#04x}");
    println!("{COMMANDS} | help | exit");
    while let Some(line) = prompt(input, "mp3> ")? {
        let words: Vec<&str> = line.split_whitespace().collect();
        match words.as_slice() {
            [] => continue,
            ["exit" | "quit" | "q"] => break,
            ["help" | "?"] => println!("{COMMANDS} | help | exit"),
            args => {
                let result = parse_command(args)
                    .and_then(|(command, data)| execute_command(port, id, command, &data));
                if let Err(err) = result {
                    eprintln!("Error: {err}");
                }
            }
        }
    }
    Ok(())
}

fn run() -> AnyResult<()> {
    let args: Vec<String> = std::env::args().skip(1).collect();
    let args: Vec<&str> = args.iter().map(String::as_str).collect();
    let (baud, args) = match args.as_slice() {
        ["--baud", rate, rest @ ..] => (Some(parse_baud(rate)?), rest),
        ["--baud"] => return Err("Specify --baud 9600 or --baud 115200".into()),
        rest => (None, rest),
    };
    match args {
        [] => {
            let mut input = io::stdin().lock();
            let Some((name, baud, mut port)) = select_port(&mut input, baud)? else {
                return Ok(());
            };
            let Some(id) = select_board(&mut input)? else {
                return Ok(());
            };
            command_prompt(&mut input, port.as_mut(), &name, id, baud)
        }
        ["-h" | "--help" | "help"] => {
            println!("{HELP}\n{COMMANDS}");
            Ok(())
        }
        [name, id] => {
            let id = board_id(id)?;
            let baud = baud.unwrap_or(DEFAULT_BAUD);
            let mut port = open_port(name, baud)?;
            command_prompt(&mut io::stdin().lock(), port.as_mut(), name, id, baud)
        }
        [name, id, args @ ..] => {
            let id = board_id(id)?;
            let (command, payload) = parse_command(args)?;
            let mut port = open_port(name, baud.unwrap_or(DEFAULT_BAUD))?;
            execute_command(port.as_mut(), id, command, &payload)
        }
        _ => Err(HELP.into()),
    }
}

fn main() {
    if let Err(e) = run() {
        eprintln!("Error: {e}");
        std::process::exit(1);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn delete_requires_an_explicit_track_or_all() {
        assert_eq!(
            parse_command(&["delete", "1"]).unwrap(),
            (5, vec![1, 0, 0, 0])
        );
        assert_eq!(parse_command(&["delet", "all"]).unwrap(), (6, vec![]));
        assert!(parse_command(&["delete", "0"]).is_err());
        assert!(parse_command(&["delete"]).is_err());
    }

    #[test]
    fn accepts_only_matching_response_across_reads() {
        assert_eq!(crc16(b"123456789"), 0x4b37);
        let mut input = frame(6, STATUS, &[]); // adapter echo
        input.extend(frame(5, STATUS | RESPONSE, &[0])); // other board
        input.extend(frame(6, STOP | RESPONSE, &[0])); // other command
        let mut bad = frame(6, STATUS | RESPONSE, &[0]);
        *bad.last_mut().unwrap() ^= 1;
        input.extend(bad);
        input.extend([b'M', b'P']);
        assert!(find_reply(&mut input, 6, STATUS).is_none());
        input.extend(&frame(6, STATUS | RESPONSE, &[0, 1, 3, 4, 0, 0, 0])[2..]);
        assert_eq!(
            find_reply(&mut input, 6, STATUS),
            Some(vec![0, 1, 3, 4, 0, 0, 0])
        );
    }

    #[test]
    fn list_uses_the_wire_format_without_a_request_number() {
        assert_eq!(
            frame(6, LIST, &[0]),
            [0x4d, 0x50, 0x33, 0x06, 0x01, 0x01, 0x00, 0x50, 0xfc]
        );
    }

    #[test]
    fn reads_number_and_title_across_catalog_pages() {
        let mut first = vec![3, 2, 1, 0, 0, 0, 0, 2, 0, 0, 0, 6];
        first.extend_from_slice("曲目".as_bytes());
        assert!(append_catalog_page(&first[..first.len() - 1], &mut Vec::new(), None).is_err());
        let mut tracks = Vec::new();
        let total = append_catalog_page(&first, &mut tracks, None).unwrap();
        assert_eq!(total, 3);
        assert_eq!(tracks.len(), 2);
        assert!(
            append_catalog_page(&[3, 1, 3, 0, 0, 0, 1, 0x80], &mut tracks, Some(total)).is_err()
        );
        let second = [3, 1, 3, 0, 0, 0, 4, b'c', b's', b'g', b'o'];
        assert_eq!(
            append_catalog_page(&second, &mut tracks, Some(total)).unwrap(),
            3
        );
        assert_eq!(
            tracks,
            [
                (1, String::new()),
                (2, String::from("曲目")),
                (3, String::from("csgo"))
            ]
        );
    }
}
