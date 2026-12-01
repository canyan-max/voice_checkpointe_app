use ed25519_dalek::{Signer, SigningKey};
use sha2::{Digest, Sha256};

const LEGACY_HEADER_SIZE: usize = 20;
const SIGNED_HEADER_SIZE: usize = 112;
pub const DEFAULT_VERSION: u32 = 0x0001_0000;
const MAGIC_LEGACY: &[u8; 4] = b"VCP1";
const MAGIC_SIGNED: &[u8; 4] = b"VCP2";
const IMAGE_APP: u32 = 1;
const APP_BASE: u32 = 0x0800_8000;
const APP_LIMIT: u32 = 0x080f_f800;
pub const MAX_IMAGE_SIZE: usize = (APP_LIMIT - APP_BASE) as usize;

pub fn parse_version(value: &str) -> Result<u32, String> {
    let parts: Vec<_> = value.split('.').collect();
    let [major, minor, patch] = parts.as_slice() else {
        return Err("版本格式应为 主.次.修订，例如 1.0.0。".into());
    };
    let invalid = "版本超出范围：主版本 0–65535，次版本和修订号 0–255。";
    let major = major.parse::<u16>().map_err(|_| invalid)?;
    let minor = minor.parse::<u8>().map_err(|_| invalid)?;
    let patch = patch.parse::<u8>().map_err(|_| invalid)?;
    Ok(u32::from(major) << 16 | u32::from(minor) << 8 | u32::from(patch))
}

pub fn version_string(value: u32) -> String {
    format!("{}.{}.{}", value >> 16, (value >> 8) & 0xff, value & 0xff)
}

fn crc32(data: impl IntoIterator<Item = u8>) -> u32 {
    let mut crc = u32::MAX;
    for byte in data {
        crc ^= u32::from(byte);
        for _ in 0..8 {
            crc = (crc >> 1) ^ (0xedb8_8320 & 0u32.wrapping_sub(crc & 1));
        }
    }
    !crc
}

fn validate_image(image: &[u8]) -> Result<(), String> {
    if !(10..=MAX_IMAGE_SIZE).contains(&image.len()) {
        return Err(format!(
            "APP 镜像大小超出范围（10–{MAX_IMAGE_SIZE} 字节）。"
        ));
    }
    if image.starts_with(MAGIC_LEGACY) || image.starts_with(MAGIC_SIGNED) {
        return Err("这是已打包的文件，请选择 Keil 输出的原始 APP BIN。".into());
    }
    let msp = u32::from_le_bytes(image[..4].try_into().unwrap());
    let reset = u32::from_le_bytes(image[4..8].try_into().unwrap());
    let entry = reset & !1;
    if !(0x2000_0001..=0x2006_0000).contains(&msp)
        || msp & 7 != 0
        || reset & 1 == 0
        || !(APP_BASE + 8..APP_BASE + image.len() as u32 - 1).contains(&entry)
    {
        return Err(
            "镜像向量不符合本板 APP 布局（入口应位于 0x08008000 起的 APP 镜像内）。".into(),
        );
    }

    Ok(())
}

fn write_prefix(output: &mut Vec<u8>, magic: &[u8; 4], version: u32, size: usize) {
    output.extend_from_slice(magic);
    output.extend_from_slice(&version.to_le_bytes());
    output.extend_from_slice(&IMAGE_APP.to_le_bytes());
    output.extend_from_slice(&(size as u32).to_le_bytes());
}

pub fn pack_legacy(image: &[u8], version: u32) -> Result<Vec<u8>, String> {
    validate_image(image)?;
    let mut output = Vec::with_capacity(LEGACY_HEADER_SIZE + image.len());
    write_prefix(&mut output, MAGIC_LEGACY, version, image.len());
    let sum = crc32(output.iter().chain(image).copied());
    output.extend_from_slice(&sum.to_le_bytes());
    output.extend_from_slice(image);
    Ok(output)
}

pub fn pack_signed(image: &[u8], version: u32, key: &SigningKey) -> Result<Vec<u8>, String> {
    validate_image(image)?;
    let mut output = Vec::with_capacity(SIGNED_HEADER_SIZE + image.len());
    write_prefix(&mut output, MAGIC_SIGNED, version, image.len());
    output.extend_from_slice(&Sha256::digest(image));
    let signature = key.sign(&output);
    output.extend_from_slice(&signature.to_bytes());
    output.extend_from_slice(image);
    Ok(output)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn image() -> Vec<u8> {
        [0x00, 0x10, 0x00, 0x20, 0x09, 0x80, 0x00, 0x08, 0xfe, 0xe7].to_vec()
    }

    #[test]
    fn crc32_standard_check_value() {
        assert_eq!(crc32(*b"123456789"), 0xcbf4_3926);
    }

    #[test]
    fn package_preserves_image_and_matches_wire_format() {
        let raw = image();
        let package = pack_legacy(&raw, parse_version("1.2.3").unwrap()).unwrap();
        assert_eq!(&package[..16], b"VCP1\x03\x02\x01\0\x01\0\0\0\x0a\0\0\0");
        assert_eq!(
            u32::from_le_bytes(package[16..20].try_into().unwrap()),
            0x7b41_1c1c
        );
        assert_eq!(&package[20..], raw);
    }

    #[test]
    fn rejects_boot_address_truncation_and_repacking() {
        let mut raw = image();
        let packed = pack_legacy(&raw, DEFAULT_VERSION).unwrap();
        assert!(pack_legacy(&packed, DEFAULT_VERSION).is_err());
        assert!(pack_legacy(&raw[..9], DEFAULT_VERSION).is_err());
        raw[5] = 0;
        assert!(pack_legacy(&raw, DEFAULT_VERSION).is_err());
    }

    #[test]
    fn signature_covers_metadata_and_payload_digest() {
        let raw = image();
        let key = SigningKey::from_bytes(&[42; 32]);
        let mut package = pack_signed(&raw, DEFAULT_VERSION, &key).unwrap();
        assert_eq!(&package[..4], b"VCP2");
        assert_eq!(&package[112..], raw);
        assert_eq!(package[16..48], Sha256::digest(&raw)[..]);
        let sig = ed25519_dalek::Signature::from_slice(&package[48..112]).unwrap();
        assert!(
            key.verifying_key()
                .verify_strict(&package[..48], &sig)
                .is_ok()
        );
        package[4] ^= 1;
        assert!(
            key.verifying_key()
                .verify_strict(&package[..48], &sig)
                .is_err()
        );
    }
}
