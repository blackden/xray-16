//! Bidirectional `.xr <-> .toml` converter for X-Ray binary registries.
//!
//! Supported formats (byte-for-byte deterministic round-trip):
//! - `gamemtl.xr` (`GAMEMTL_VERSION_COP = 1`): materials & interaction pairs
//! - `particles.xr` (`PS_VERSION = 1`): `CPEDef` effects (all 31 PAPI actions) & `CPGDef` groups
//! - `senvironment.xr` (`sdef_env_version = 3|4`): acoustic EFX reverb presets
//!
//! Extensible scaffold:
//! - `lanims.xr` (`XrRegistryKind::Lanims`) reserved for light animation curves.

use std::fs;
use std::path::{Path, PathBuf};

use serde::de::{self, Visitor};
use serde::{Deserialize, Deserializer, Serialize, Serializer};

use crate::cli::{PakPackXrArgs, PakUnpackXrArgs, XrKindArg};
use crate::report::{EXIT_FAILURE, Report};

const CHUNK_COMPRESSED_FLAG: u32 = 0x8000_0000;

// --- gamemtl.xr chunk IDs ---
const GAMEMTLS_CHUNK_VERSION: u32 = 0x1000;
const GAMEMTLS_CHUNK_AUTOINC: u32 = 0x1001;
const GAMEMTLS_CHUNK_MTLS: u32 = 0x1002;
const GAMEMTLS_CHUNK_MTLS_PAIR: u32 = 0x1003;

const GAMEMTL_CHUNK_MAIN: u32 = 0x1000;
const GAMEMTL_CHUNK_FLAGS: u32 = 0x1001;
const GAMEMTL_CHUNK_PHYSICS: u32 = 0x1002;
const GAMEMTL_CHUNK_FACTORS: u32 = 0x1003;
const GAMEMTL_CHUNK_FLOTATION: u32 = 0x1004;
const GAMEMTL_CHUNK_DESC: u32 = 0x1005;
const GAMEMTL_CHUNK_INJURIOUS: u32 = 0x1006;
const GAMEMTL_CHUNK_DENSITY: u32 = 0x1007;
const GAMEMTL_CHUNK_FACTORS_MP: u32 = 0x1008;
const GAMEMTL_CHUNK_ACOUSTICS: u32 = 0x1009;

const GAMEMTLPAIR_CHUNK_PAIR: u32 = 0x1000;
const GAMEMTLPAIR_CHUNK_BREAKING: u32 = 0x1002;
const GAMEMTLPAIR_CHUNK_STEP: u32 = 0x1003;
const GAMEMTLPAIR_CHUNK_COLLIDE: u32 = 0x1005;

// --- particles.xr chunk IDs ---
const PS_CHUNK_VERSION: u32 = 0x0001;
const PS_CHUNK_FIRSTGEN: u32 = 0x0002;
const PS_CHUNK_SECONDGEN: u32 = 0x0003;
const PS_CHUNK_THIRDGEN: u32 = 0x0004;

const PED_CHUNK_VERSION: u32 = 0x0001;
const PED_CHUNK_NAME: u32 = 0x0002;
const PED_CHUNK_EFFECTDATA: u32 = 0x0003;
const PED_CHUNK_ACTIONLIST: u32 = 0x0004;
const PED_CHUNK_FLAGS: u32 = 0x0005;
const PED_CHUNK_FRAME: u32 = 0x0006;
const PED_CHUNK_SPRITE: u32 = 0x0007;
const PED_CHUNK_TIMELIMIT: u32 = 0x0008;
const PED_CHUNK_TIMELIMIT2: u32 = 0x0009;
const PED_CHUNK_SOURCETEXT: u32 = 0x0020;
const PED_CHUNK_COLLISION: u32 = 0x0021;
const PED_CHUNK_VEL_SCALE: u32 = 0x0022;
const PED_CHUNK_EDATA: u32 = 0x0024;
const PED_CHUNK_ALIGN_TO_PATH: u32 = 0x0025;

const PGD_CHUNK_VERSION: u32 = 0x0001;
const PGD_CHUNK_NAME: u32 = 0x0002;
const PGD_CHUNK_FLAGS: u32 = 0x0003;
const PGD_CHUNK_EFFECTS: u32 = 0x0004;
const PGD_CHUNK_TIME_LIMIT: u32 = 0x0005;

/// Windows-1251 mapping table for bytes `0x80..=0xFF`.
const CP1251_HIGH: [char; 128] = [
    '\u{0402}', '\u{0403}', '\u{201A}', '\u{0453}', '\u{201E}', '\u{2026}', '\u{2020}', '\u{2021}',
    '\u{20AC}', '\u{2030}', '\u{0409}', '\u{2039}', '\u{040A}', '\u{040C}', '\u{040B}', '\u{040F}',
    '\u{0452}', '\u{2018}', '\u{2019}', '\u{201C}', '\u{201D}', '\u{2022}', '\u{2013}', '\u{2014}',
    '\u{0098}', '\u{2122}', '\u{0459}', '\u{203A}', '\u{045A}', '\u{045C}', '\u{045B}', '\u{045F}',
    '\u{00A0}', '\u{040E}', '\u{045E}', '\u{0408}', '\u{00A4}', '\u{0490}', '\u{00A6}', '\u{00A7}',
    '\u{0401}', '\u{00A9}', '\u{0404}', '\u{00AB}', '\u{00AC}', '\u{00AD}', '\u{00AE}', '\u{0407}',
    '\u{00B0}', '\u{00B1}', '\u{0406}', '\u{0456}', '\u{0491}', '\u{00B5}', '\u{00B6}', '\u{00B7}',
    '\u{0451}', '\u{2116}', '\u{0454}', '\u{00BB}', '\u{0458}', '\u{0405}', '\u{0455}', '\u{0457}',
    '\u{0410}', '\u{0411}', '\u{0412}', '\u{0413}', '\u{0414}', '\u{0415}', '\u{0416}', '\u{0417}',
    '\u{0418}', '\u{0419}', '\u{041A}', '\u{041B}', '\u{041C}', '\u{041D}', '\u{041E}', '\u{041F}',
    '\u{0420}', '\u{0421}', '\u{0422}', '\u{0423}', '\u{0424}', '\u{0425}', '\u{0426}', '\u{0427}',
    '\u{0428}', '\u{0429}', '\u{042A}', '\u{042B}', '\u{042C}', '\u{042D}', '\u{042E}', '\u{042F}',
    '\u{0430}', '\u{0431}', '\u{0432}', '\u{0433}', '\u{0434}', '\u{0435}', '\u{0436}', '\u{0437}',
    '\u{0438}', '\u{0439}', '\u{043A}', '\u{043B}', '\u{043C}', '\u{043D}', '\u{043E}', '\u{043F}',
    '\u{0440}', '\u{0441}', '\u{0442}', '\u{0443}', '\u{0444}', '\u{0445}', '\u{0446}', '\u{0447}',
    '\u{0448}', '\u{0449}', '\u{044A}', '\u{044B}', '\u{044C}', '\u{044D}', '\u{044E}', '\u{044F}',
];

fn cp1251_to_utf8(bytes: &[u8]) -> String {
    let mut out = String::with_capacity(bytes.len());
    for &b in bytes {
        if b < 0x80 {
            out.push(b as char);
        } else {
            out.push(CP1251_HIGH[(b - 0x80) as usize]);
        }
    }
    out
}

fn utf8_to_cp1251(s: &str) -> Result<Vec<u8>, String> {
    let mut out = Vec::with_capacity(s.len());
    for ch in s.chars() {
        let code = ch as u32;
        if code < 0x80 {
            out.push(code as u8);
            continue;
        }
        let mut found = None;
        for (idx, &mapped) in CP1251_HIGH.iter().enumerate() {
            if mapped == ch {
                found = Some(0x80u8 + idx as u8);
                break;
            }
        }
        match found {
            Some(b) => out.push(b),
            None => {
                return Err(format!(
                    "character '{ch}' (U+{code:04X}) cannot be encoded as Windows-1251"
                ));
            }
        }
    }
    Ok(out)
}

fn hex_encode(bytes: &[u8]) -> String {
    let mut out = String::with_capacity(bytes.len() * 2);
    for &b in bytes {
        use std::fmt::Write;
        let _ = write!(out, "{b:02x}");
    }
    out
}

fn hex_decode(s: &str) -> Result<Vec<u8>, String> {
    let trimmed = s.trim();
    if trimmed.is_empty() {
        return Ok(Vec::new());
    }
    if !trimmed.len().is_multiple_of(2) {
        return Err(format!("invalid hex string length {}", trimmed.len()));
    }
    let mut out = Vec::with_capacity(trimmed.len() / 2);
    let raw = trimmed.as_bytes();
    for i in (0..raw.len()).step_by(2) {
        let hi = (raw[i] as char)
            .to_digit(16)
            .ok_or_else(|| format!("invalid hex digit '{}' at offset {i}", raw[i] as char))?;
        let lo = (raw[i + 1] as char)
            .to_digit(16)
            .ok_or_else(|| format!("invalid hex digit '{}' at offset {}", raw[i + 1] as char, i + 1))?;
        out.push(((hi << 4) | lo) as u8);
    }
    Ok(out)
}

/// Lossless IEEE-754 `f32` storing raw 32-bit pattern.
///
/// Finite values (excluding `-0.0f`) serialize as clean shortest-decimal TOML floats
/// that round-trip bit-identically via Rust's Ryū formatter/parser. Non-finite values
/// and `-0.0f` serialize as `"bits:0xXXXXXXXX"`.
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub struct XrF32(pub u32);

impl Serialize for XrF32 {
    fn serialize<S: Serializer>(&self, serializer: S) -> Result<S::Ok, S::Error> {
        let f = f32::from_bits(self.0);
        if f.is_finite() && self.0 != 0x8000_0000 {
            let dec: f64 = f
                .to_string()
                .parse()
                .map_err(|_| serde::ser::Error::custom("failed to format finite f32"))?;
            serializer.serialize_f64(dec)
        } else {
            serializer.serialize_str(&format!("bits:0x{:08x}", self.0))
        }
    }
}

impl<'de> Deserialize<'de> for XrF32 {
    fn deserialize<D: Deserializer<'de>>(deserializer: D) -> Result<Self, D::Error> {
        struct XrF32Visitor;
        impl Visitor<'_> for XrF32Visitor {
            type Value = XrF32;

            fn expecting(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
                f.write_str("a float, integer, or 'bits:0xXXXXXXXX' string")
            }

            fn visit_f64<E: de::Error>(self, v: f64) -> Result<XrF32, E> {
                Ok(XrF32((v as f32).to_bits()))
            }

            fn visit_i64<E: de::Error>(self, v: i64) -> Result<XrF32, E> {
                Ok(XrF32((v as f32).to_bits()))
            }

            fn visit_u64<E: de::Error>(self, v: u64) -> Result<XrF32, E> {
                Ok(XrF32((v as f32).to_bits()))
            }

            fn visit_str<E: de::Error>(self, v: &str) -> Result<XrF32, E> {
                if let Some(hex) = v
                    .strip_prefix("bits:0x")
                    .or_else(|| v.strip_prefix("bits:0X"))
                {
                    let bits = u32::from_str_radix(hex, 16)
                        .map_err(|_| E::custom(format!("invalid XrF32 hex bits '{v}'")))?;
                    return Ok(XrF32(bits));
                }
                let f: f32 = v
                    .parse()
                    .map_err(|_| E::custom(format!("invalid XrF32 value '{v}'")))?;
                Ok(XrF32(f.to_bits()))
            }
        }
        deserializer.deserialize_any(XrF32Visitor)
    }
}

// --- Binary chunk reader/writer ---

struct Reader<'a> {
    buf: &'a [u8],
    pos: usize,
}

impl<'a> Reader<'a> {
    fn new(buf: &'a [u8]) -> Self {
        Self { buf, pos: 0 }
    }

    fn remaining(&self) -> usize {
        self.buf.len().saturating_sub(self.pos)
    }

    fn read_bytes(&mut self, n: usize) -> Result<&'a [u8], String> {
        if self.remaining() < n {
            return Err(format!(
                "unexpected EOF at offset {} (need {n} bytes, have {})",
                self.pos,
                self.remaining()
            ));
        }
        let slice = &self.buf[self.pos..self.pos + n];
        self.pos += n;
        Ok(slice)
    }

    fn r_u16(&mut self) -> Result<u16, String> {
        let b = self.read_bytes(2)?;
        Ok(u16::from_le_bytes([b[0], b[1]]))
    }

    fn r_u32(&mut self) -> Result<u32, String> {
        let b = self.read_bytes(4)?;
        Ok(u32::from_le_bytes([b[0], b[1], b[2], b[3]]))
    }

    fn r_i32(&mut self) -> Result<i32, String> {
        Ok(self.r_u32()? as i32)
    }

    fn r_f32(&mut self) -> Result<XrF32, String> {
        Ok(XrF32(self.r_u32()?))
    }

    fn r_vec2(&mut self) -> Result<[XrF32; 2], String> {
        Ok([self.r_f32()?, self.r_f32()?])
    }

    fn r_vec3(&mut self) -> Result<[XrF32; 3], String> {
        Ok([self.r_f32()?, self.r_f32()?, self.r_f32()?])
    }

    fn r_stringz(&mut self) -> Result<String, String> {
        let rest = &self.buf[self.pos..];
        let rel = rest
            .iter()
            .position(|&b| b == 0)
            .ok_or_else(|| format!("unterminated stringZ at offset {}", self.pos))?;
        let raw = &rest[..rel];
        self.pos += rel + 1;
        Ok(cp1251_to_utf8(raw))
    }
}

fn parse_chunks(buf: &[u8]) -> Result<Vec<(u32, &[u8])>, String> {
    let mut r = Reader::new(buf);
    let mut out = Vec::new();
    while r.remaining() > 0 {
        if r.remaining() < 8 {
            return Err(format!(
                "truncated chunk header at offset {} ({} trailing bytes)",
                r.pos,
                r.remaining()
            ));
        }
        let raw_id = r.r_u32()?;
        if (raw_id & CHUNK_COMPRESSED_FLAG) != 0 {
            return Err(format!(
                "compressed chunk 0x{raw_id:08x} is not supported for .xr registries"
            ));
        }
        let size = r.r_u32()? as usize;
        let payload = r.read_bytes(size)?;
        out.push((raw_id, payload));
    }
    Ok(out)
}

struct Writer {
    buf: Vec<u8>,
}

impl Writer {
    fn new() -> Self {
        Self { buf: Vec::new() }
    }

    fn w_u16(&mut self, v: u16) {
        self.buf.extend_from_slice(&v.to_le_bytes());
    }

    fn w_u32(&mut self, v: u32) {
        self.buf.extend_from_slice(&v.to_le_bytes());
    }

    fn w_i32(&mut self, v: i32) {
        self.w_u32(v as u32);
    }

    fn w_f32(&mut self, v: XrF32) {
        self.w_u32(v.0);
    }

    fn w_vec2(&mut self, v: [XrF32; 2]) {
        self.w_f32(v[0]);
        self.w_f32(v[1]);
    }

    fn w_vec3(&mut self, v: [XrF32; 3]) {
        self.w_f32(v[0]);
        self.w_f32(v[1]);
        self.w_f32(v[2]);
    }

    fn w_stringz(&mut self, s: &str) -> Result<(), String> {
        if s.contains('\0') {
            return Err(format!("stringZ cannot contain embedded NUL byte: {s:?}"));
        }
        let encoded = utf8_to_cp1251(s)?;
        self.buf.extend_from_slice(&encoded);
        self.buf.push(0);
        Ok(())
    }

    fn w_chunk(&mut self, id: u32, payload: &[u8]) -> Result<(), String> {
        let len = u32::try_from(payload.len())
            .map_err(|_| format!("chunk 0x{id:08x} exceeds 4 GiB"))?;
        self.w_u32(id);
        self.w_u32(len);
        self.buf.extend_from_slice(payload);
        Ok(())
    }

    fn finish(self) -> Vec<u8> {
        self.buf
    }
}

fn split_csv(s: &str) -> Vec<String> {
    if s.is_empty() {
        Vec::new()
    } else {
        s.split(',').map(str::to_string).collect()
    }
}

fn join_csv(items: &[String]) -> String {
    items.join(",")
}

// --- Registry kind enum ---

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum XrRegistryKind {
    Gamemtl,
    Particles,
    Senvironment,
    Lanims,
}

impl XrRegistryKind {
    fn from_arg(arg: XrKindArg) -> Option<Self> {
        match arg {
            XrKindArg::Auto => None,
            XrKindArg::Gamemtl => Some(Self::Gamemtl),
            XrKindArg::Particles => Some(Self::Particles),
            XrKindArg::Senvironment => Some(Self::Senvironment),
            XrKindArg::Lanims => Some(Self::Lanims),
        }
    }

    fn detect(path: &Path, bytes: &[u8]) -> Result<Self, String> {
        if let Some(stem) = path.file_stem().and_then(|s| s.to_str()) {
            match stem.to_ascii_lowercase().as_str() {
                "gamemtl" => return Ok(Self::Gamemtl),
                "particles" => return Ok(Self::Particles),
                "senvironment" => return Ok(Self::Senvironment),
                "lanims" => return Ok(Self::Lanims),
                _ => {}
            }
        }
        let chunks = parse_chunks(bytes)?;
        let ids: Vec<u32> = chunks.iter().map(|(id, _)| *id).collect();
        if ids.contains(&GAMEMTLS_CHUNK_VERSION) && ids.contains(&GAMEMTLS_CHUNK_AUTOINC) {
            return Ok(Self::Gamemtl);
        }
        if ids.contains(&PS_CHUNK_VERSION)
            && (ids.contains(&PS_CHUNK_SECONDGEN) || ids.contains(&PS_CHUNK_THIRDGEN))
        {
            return Ok(Self::Particles);
        }
        if let Some((0, payload)) = chunks.first()
            && payload.len() >= 4
        {
            let ver = u32::from_le_bytes([payload[0], payload[1], payload[2], payload[3]]);
            if ver == 3 || ver == 4 {
                return Ok(Self::Senvironment);
            }
        }
        Err(format!(
            "cannot auto-detect .xr registry kind for '{}' (use --kind)",
            path.display()
        ))
    }
}

#[derive(Debug, Deserialize)]
struct FormatHeader {
    format: XrRegistryKind,
}

// =============================================================================================
// Format 1: gamemtl.xr
// =============================================================================================

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct GameMtlDoc {
    pub format: XrRegistryKind,
    pub schema_version: u32,
    pub version: u16,
    pub material_autoinc: u32,
    pub pair_autoinc: u32,
    #[serde(default)]
    pub materials: Vec<MaterialEntry>,
    #[serde(default)]
    pub pairs: Vec<MaterialPairEntry>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct AcousticsDef {
    pub absorption: [XrF32; 3],
    pub scattering: XrF32,
    pub transmission: [XrF32; 3],
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct MaterialEntry {
    pub id: i32,
    pub name: String,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub desc: Option<String>,
    pub flags: u32,
    pub friction: XrF32,
    pub damping: XrF32,
    pub spring: XrF32,
    pub bounce_start_velocity: XrF32,
    pub bouncing: XrF32,
    pub shoot_factor: XrF32,
    pub bounce_damage_factor: XrF32,
    pub vis_transparency_factor: XrF32,
    pub snd_occlusion_factor: XrF32,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub shoot_factor_mp: Option<XrF32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub flotation_factor: Option<XrF32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub injurious_speed: Option<XrF32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub density_factor: Option<XrF32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub acoustics: Option<AcousticsDef>,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub chunk_order: Vec<u32>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct MaterialPairEntry {
    pub mtl0: i32,
    pub mtl1: i32,
    pub id: i32,
    pub id_parent: i32,
    pub own_props: u32,
    #[serde(default)]
    pub breaking_sounds: Vec<String>,
    #[serde(default)]
    pub step_sounds: Vec<String>,
    #[serde(default)]
    pub collide_sounds: Vec<String>,
    #[serde(default)]
    pub collide_particles: Vec<String>,
    #[serde(default)]
    pub collide_marks: Vec<String>,
}

const DEFAULT_MTL_ORDER: &[u32] = &[
    GAMEMTL_CHUNK_MAIN,
    GAMEMTL_CHUNK_DESC,
    GAMEMTL_CHUNK_FLAGS,
    GAMEMTL_CHUNK_PHYSICS,
    GAMEMTL_CHUNK_FACTORS,
    GAMEMTL_CHUNK_FACTORS_MP,
    GAMEMTL_CHUNK_FLOTATION,
    GAMEMTL_CHUNK_INJURIOUS,
    GAMEMTL_CHUNK_DENSITY,
    GAMEMTL_CHUNK_ACOUSTICS,
];

pub fn unpack_gamemtl(bytes: &[u8]) -> Result<GameMtlDoc, String> {
    let top = parse_chunks(bytes)?;
    let mut version = None;
    let mut material_autoinc = 0u32;
    let mut pair_autoinc = 0u32;
    let mut have_autoinc = false;
    let mut materials = Vec::new();
    let mut pairs = Vec::new();

    for (cid, payload) in top {
        match cid {
            GAMEMTLS_CHUNK_VERSION => {
                let mut r = Reader::new(payload);
                version = Some(r.r_u16()?);
            }
            GAMEMTLS_CHUNK_AUTOINC => {
                let mut r = Reader::new(payload);
                material_autoinc = r.r_u32()?;
                pair_autoinc = r.r_u32()?;
                have_autoinc = true;
            }
            GAMEMTLS_CHUNK_MTLS => {
                for (idx, mb) in parse_chunks(payload)? {
                    let entry = parse_material(mb)
                        .map_err(|e| format!("gamemtl material #{idx}: {e}"))?;
                    materials.push(entry);
                }
            }
            GAMEMTLS_CHUNK_MTLS_PAIR => {
                for (idx, pb) in parse_chunks(payload)? {
                    let entry = parse_material_pair(pb)
                        .map_err(|e| format!("gamemtl pair #{idx}: {e}"))?;
                    pairs.push(entry);
                }
            }
            other => {
                return Err(format!("gamemtl: unexpected top-level chunk 0x{other:04x}"));
            }
        }
    }

    let version = version.ok_or_else(|| "gamemtl: missing VERSION chunk (0x1000)".to_string())?;
    if !have_autoinc {
        return Err("gamemtl: missing AUTOINC chunk (0x1001)".to_string());
    }

    Ok(GameMtlDoc {
        format: XrRegistryKind::Gamemtl,
        schema_version: 1,
        version,
        material_autoinc,
        pair_autoinc,
        materials,
        pairs,
    })
}

fn parse_material(buf: &[u8]) -> Result<MaterialEntry, String> {
    let sub = parse_chunks(buf)?;
    let mut id = 0i32;
    let mut name = String::new();
    let mut desc = None;
    let mut flags = 0u32;
    let mut friction = XrF32(1.0f32.to_bits());
    let mut damping = XrF32(1.0f32.to_bits());
    let mut spring = XrF32(1.0f32.to_bits());
    let mut bounce_start_velocity = XrF32(0);
    let mut bouncing = XrF32(0.1f32.to_bits());
    let mut shoot_factor = XrF32(0);
    let mut bounce_damage_factor = XrF32(1.0f32.to_bits());
    let mut vis_transparency_factor = XrF32(0);
    let mut snd_occlusion_factor = XrF32(0);
    let mut shoot_factor_mp = None;
    let mut flotation_factor = None;
    let mut injurious_speed = None;
    let mut density_factor = None;
    let mut acoustics = None;

    let mut order = Vec::with_capacity(sub.len());
    for (sc, sb) in sub {
        order.push(sc);
        let mut r = Reader::new(sb);
        match sc {
            GAMEMTL_CHUNK_MAIN => {
                id = r.r_i32()?;
                name = r.r_stringz()?;
            }
            GAMEMTL_CHUNK_DESC => {
                desc = Some(r.r_stringz()?);
            }
            GAMEMTL_CHUNK_FLAGS => {
                flags = r.r_u32()?;
            }
            GAMEMTL_CHUNK_PHYSICS => {
                friction = r.r_f32()?;
                damping = r.r_f32()?;
                spring = r.r_f32()?;
                bounce_start_velocity = r.r_f32()?;
                bouncing = r.r_f32()?;
            }
            GAMEMTL_CHUNK_FACTORS => {
                shoot_factor = r.r_f32()?;
                bounce_damage_factor = r.r_f32()?;
                vis_transparency_factor = r.r_f32()?;
                snd_occlusion_factor = r.r_f32()?;
            }
            GAMEMTL_CHUNK_FACTORS_MP => {
                shoot_factor_mp = Some(r.r_f32()?);
            }
            GAMEMTL_CHUNK_FLOTATION => {
                flotation_factor = Some(r.r_f32()?);
            }
            GAMEMTL_CHUNK_INJURIOUS => {
                injurious_speed = Some(r.r_f32()?);
            }
            GAMEMTL_CHUNK_DENSITY => {
                density_factor = Some(r.r_f32()?);
            }
            GAMEMTL_CHUNK_ACOUSTICS => {
                let absorption = r.r_vec3()?;
                let scattering = r.r_f32()?;
                let transmission = r.r_vec3()?;
                acoustics = Some(AcousticsDef {
                    absorption,
                    scattering,
                    transmission,
                });
            }
            other => {
                return Err(format!("unexpected material sub-chunk 0x{other:04x}"));
            }
        }
        if r.remaining() != 0 {
            return Err(format!(
                "sub-chunk 0x{sc:04x} has {} trailing bytes",
                r.remaining()
            ));
        }
    }

    // Omit chunk_order in TOML when it matches the canonical CoP layout.
    let canonical_present: Vec<u32> = DEFAULT_MTL_ORDER
        .iter()
        .copied()
        .filter(|id| order.contains(id))
        .collect();
    let chunk_order = if order == canonical_present {
        Vec::new()
    } else {
        order
    };

    Ok(MaterialEntry {
        id,
        name,
        desc,
        flags,
        friction,
        damping,
        spring,
        bounce_start_velocity,
        bouncing,
        shoot_factor,
        bounce_damage_factor,
        vis_transparency_factor,
        snd_occlusion_factor,
        shoot_factor_mp,
        flotation_factor,
        injurious_speed,
        density_factor,
        acoustics,
        chunk_order,
    })
}

fn parse_material_pair(buf: &[u8]) -> Result<MaterialPairEntry, String> {
    let mut mtl0 = 0i32;
    let mut mtl1 = 0i32;
    let mut id = 0i32;
    let mut id_parent = -1i32;
    let mut own_props = 0u32;
    let mut breaking_sounds = Vec::new();
    let mut step_sounds = Vec::new();
    let mut collide_sounds = Vec::new();
    let mut collide_particles = Vec::new();
    let mut collide_marks = Vec::new();

    for (sc, sb) in parse_chunks(buf)? {
        let mut r = Reader::new(sb);
        match sc {
            GAMEMTLPAIR_CHUNK_PAIR => {
                mtl0 = r.r_i32()?;
                mtl1 = r.r_i32()?;
                id = r.r_i32()?;
                id_parent = r.r_i32()?;
                own_props = r.r_u32()?;
            }
            GAMEMTLPAIR_CHUNK_BREAKING => {
                breaking_sounds = split_csv(&r.r_stringz()?);
            }
            GAMEMTLPAIR_CHUNK_STEP => {
                step_sounds = split_csv(&r.r_stringz()?);
            }
            GAMEMTLPAIR_CHUNK_COLLIDE => {
                collide_sounds = split_csv(&r.r_stringz()?);
                collide_particles = split_csv(&r.r_stringz()?);
                collide_marks = split_csv(&r.r_stringz()?);
            }
            other => {
                return Err(format!("unexpected pair sub-chunk 0x{other:04x}"));
            }
        }
        if r.remaining() != 0 {
            return Err(format!(
                "pair sub-chunk 0x{sc:04x} has {} trailing bytes",
                r.remaining()
            ));
        }
    }

    Ok(MaterialPairEntry {
        mtl0,
        mtl1,
        id,
        id_parent,
        own_props,
        breaking_sounds,
        step_sounds,
        collide_sounds,
        collide_particles,
        collide_marks,
    })
}

pub fn pack_gamemtl(doc: &GameMtlDoc) -> Result<Vec<u8>, String> {
    let mut top = Writer::new();

    let mut ver = Writer::new();
    ver.w_u16(doc.version);
    top.w_chunk(GAMEMTLS_CHUNK_VERSION, &ver.finish())?;

    let mut autoinc = Writer::new();
    autoinc.w_u32(doc.material_autoinc);
    autoinc.w_u32(doc.pair_autoinc);
    top.w_chunk(GAMEMTLS_CHUNK_AUTOINC, &autoinc.finish())?;

    let mut mtls_w = Writer::new();
    for (idx, m) in doc.materials.iter().enumerate() {
        let mut mw = Writer::new();
        let order: &[u32] = if m.chunk_order.is_empty() {
            DEFAULT_MTL_ORDER
        } else {
            &m.chunk_order
        };
        for &sc in order {
            match sc {
                GAMEMTL_CHUNK_MAIN => {
                    let mut c = Writer::new();
                    c.w_i32(m.id);
                    c.w_stringz(&m.name)?;
                    mw.w_chunk(sc, &c.finish())?;
                }
                GAMEMTL_CHUNK_DESC => {
                    if let Some(desc) = &m.desc {
                        let mut c = Writer::new();
                        c.w_stringz(desc)?;
                        mw.w_chunk(sc, &c.finish())?;
                    }
                }
                GAMEMTL_CHUNK_FLAGS => {
                    let mut c = Writer::new();
                    c.w_u32(m.flags);
                    mw.w_chunk(sc, &c.finish())?;
                }
                GAMEMTL_CHUNK_PHYSICS => {
                    let mut c = Writer::new();
                    c.w_f32(m.friction);
                    c.w_f32(m.damping);
                    c.w_f32(m.spring);
                    c.w_f32(m.bounce_start_velocity);
                    c.w_f32(m.bouncing);
                    mw.w_chunk(sc, &c.finish())?;
                }
                GAMEMTL_CHUNK_FACTORS => {
                    let mut c = Writer::new();
                    c.w_f32(m.shoot_factor);
                    c.w_f32(m.bounce_damage_factor);
                    c.w_f32(m.vis_transparency_factor);
                    c.w_f32(m.snd_occlusion_factor);
                    mw.w_chunk(sc, &c.finish())?;
                }
                GAMEMTL_CHUNK_FACTORS_MP => {
                    if let Some(v) = m.shoot_factor_mp {
                        let mut c = Writer::new();
                        c.w_f32(v);
                        mw.w_chunk(sc, &c.finish())?;
                    }
                }
                GAMEMTL_CHUNK_FLOTATION => {
                    if let Some(v) = m.flotation_factor {
                        let mut c = Writer::new();
                        c.w_f32(v);
                        mw.w_chunk(sc, &c.finish())?;
                    }
                }
                GAMEMTL_CHUNK_INJURIOUS => {
                    if let Some(v) = m.injurious_speed {
                        let mut c = Writer::new();
                        c.w_f32(v);
                        mw.w_chunk(sc, &c.finish())?;
                    }
                }
                GAMEMTL_CHUNK_DENSITY => {
                    if let Some(v) = m.density_factor {
                        let mut c = Writer::new();
                        c.w_f32(v);
                        mw.w_chunk(sc, &c.finish())?;
                    }
                }
                GAMEMTL_CHUNK_ACOUSTICS => {
                    if let Some(ac) = &m.acoustics {
                        let mut c = Writer::new();
                        c.w_vec3(ac.absorption);
                        c.w_f32(ac.scattering);
                        c.w_vec3(ac.transmission);
                        mw.w_chunk(sc, &c.finish())?;
                    }
                }
                other => {
                    return Err(format!("gamemtl material #{idx}: unsupported chunk 0x{other:04x}"));
                }
            }
        }
        mtls_w.w_chunk(idx as u32, &mw.finish())?;
    }
    top.w_chunk(GAMEMTLS_CHUNK_MTLS, &mtls_w.finish())?;

    let mut pairs_w = Writer::new();
    for (idx, p) in doc.pairs.iter().enumerate() {
        let mut pw = Writer::new();

        let mut c0 = Writer::new();
        c0.w_i32(p.mtl0);
        c0.w_i32(p.mtl1);
        c0.w_i32(p.id);
        c0.w_i32(p.id_parent);
        c0.w_u32(p.own_props);
        pw.w_chunk(GAMEMTLPAIR_CHUNK_PAIR, &c0.finish())?;

        let mut c2 = Writer::new();
        c2.w_stringz(&join_csv(&p.breaking_sounds))?;
        pw.w_chunk(GAMEMTLPAIR_CHUNK_BREAKING, &c2.finish())?;

        let mut c3 = Writer::new();
        c3.w_stringz(&join_csv(&p.step_sounds))?;
        pw.w_chunk(GAMEMTLPAIR_CHUNK_STEP, &c3.finish())?;

        let mut c5 = Writer::new();
        c5.w_stringz(&join_csv(&p.collide_sounds))?;
        c5.w_stringz(&join_csv(&p.collide_particles))?;
        c5.w_stringz(&join_csv(&p.collide_marks))?;
        pw.w_chunk(GAMEMTLPAIR_CHUNK_COLLIDE, &c5.finish())?;

        pairs_w.w_chunk(idx as u32, &pw.finish())?;
    }
    top.w_chunk(GAMEMTLS_CHUNK_MTLS_PAIR, &pairs_w.finish())?;

    Ok(top.finish())
}

// =============================================================================================
// Format 2: particles.xr
// =============================================================================================

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ParticlesDoc {
    pub format: XrRegistryKind,
    pub schema_version: u32,
    pub version: u16,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub first_gen_hex: Option<String>,
    #[serde(default)]
    pub effects: Vec<ParticleEffectEntry>,
    #[serde(default)]
    pub groups: Vec<ParticleGroupEntry>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ParticleEffectEntry {
    pub version: u16,
    pub name: String,
    pub max_particles: u32,
    pub flags: u32,
    #[serde(default)]
    pub actions: Vec<ParticleActionEntry>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub sprite: Option<SpriteDef>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub frame: Option<FrameDef>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub time_limit: Option<XrF32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub time_limit2: Option<XrF32>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub source_text: Option<String>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub collision: Option<CollisionDef>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub velocity_scale: Option<[XrF32; 3]>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub align_to_path: Option<[XrF32; 3]>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub editor_data_hex: Option<String>,
    #[serde(default, skip_serializing_if = "Vec::is_empty")]
    pub chunk_order: Vec<u32>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct SpriteDef {
    pub shader: String,
    pub texture: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct FrameDef {
    pub tex_size: [XrF32; 2],
    pub reserved: [XrF32; 2],
    pub dim_x: i32,
    pub frame_count: i32,
    pub speed: XrF32,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct CollisionDef {
    pub one_minus_friction: XrF32,
    pub resilience: XrF32,
    pub sqr_cutoff: XrF32,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ParticleDomain {
    pub kind: String,
    pub p1: [XrF32; 3],
    pub p2: [XrF32; 3],
    pub u: [XrF32; 3],
    pub v: [XrF32; 3],
    pub radius1: XrF32,
    pub radius2: XrF32,
    pub radius1_sqr: XrF32,
    pub radius2_sqr: XrF32,
}

fn domain_type_to_str(t: u32) -> Result<&'static str, String> {
    match t {
        0 => Ok("point"),
        1 => Ok("line"),
        2 => Ok("triangle"),
        3 => Ok("plane"),
        4 => Ok("box"),
        5 => Ok("sphere"),
        6 => Ok("cylinder"),
        7 => Ok("cone"),
        8 => Ok("blob"),
        9 => Ok("disc"),
        10 => Ok("rectangle"),
        other => Err(format!("unknown PDomainEnum value {other}")),
    }
}

fn str_to_domain_type(s: &str) -> Result<u32, String> {
    match s {
        "point" => Ok(0),
        "line" => Ok(1),
        "triangle" => Ok(2),
        "plane" => Ok(3),
        "box" => Ok(4),
        "sphere" => Ok(5),
        "cylinder" => Ok(6),
        "cone" => Ok(7),
        "blob" => Ok(8),
        "disc" => Ok(9),
        "rectangle" => Ok(10),
        other => Err(format!("unknown particle domain kind '{other}'")),
    }
}

fn read_domain(r: &mut Reader<'_>) -> Result<ParticleDomain, String> {
    let kind = domain_type_to_str(r.r_u32()?)?.to_string();
    Ok(ParticleDomain {
        kind,
        p1: r.r_vec3()?,
        p2: r.r_vec3()?,
        u: r.r_vec3()?,
        v: r.r_vec3()?,
        radius1: r.r_f32()?,
        radius2: r.r_f32()?,
        radius1_sqr: r.r_f32()?,
        radius2_sqr: r.r_f32()?,
    })
}

fn write_domain(w: &mut Writer, d: &ParticleDomain) -> Result<(), String> {
    w.w_u32(str_to_domain_type(&d.kind)?);
    w.w_vec3(d.p1);
    w.w_vec3(d.p2);
    w.w_vec3(d.u);
    w.w_vec3(d.v);
    w.w_f32(d.radius1);
    w.w_f32(d.radius2);
    w.w_f32(d.radius1_sqr);
    w.w_f32(d.radius2_sqr);
    Ok(())
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ParticleActionEntry {
    pub flags: u32,
    #[serde(flatten)]
    pub kind: ParticleActionKind,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(tag = "type", rename_all = "snake_case")]
pub enum ParticleActionKind {
    Avoid {
        position: ParticleDomain,
        look_ahead: XrF32,
        magnitude: XrF32,
        epsilon: XrF32,
    },
    Bounce {
        position: ParticleDomain,
        one_minus_friction: XrF32,
        resilience: XrF32,
        cutoff_sqr: XrF32,
    },
    CopyVertexB {
        copy_pos: u32,
    },
    Damping {
        damping: [XrF32; 3],
        vlow_sqr: XrF32,
        vhigh_sqr: XrF32,
    },
    Explosion {
        center: [XrF32; 3],
        velocity: XrF32,
        magnitude: XrF32,
        stdev: XrF32,
        age: XrF32,
        epsilon: XrF32,
    },
    Follow {
        magnitude: XrF32,
        epsilon: XrF32,
        max_radius: XrF32,
    },
    Gravitate {
        magnitude: XrF32,
        epsilon: XrF32,
        max_radius: XrF32,
    },
    Gravity {
        direction: [XrF32; 3],
    },
    Jet {
        center: [XrF32; 3],
        acc: ParticleDomain,
        magnitude: XrF32,
        epsilon: XrF32,
        max_radius: XrF32,
    },
    KillOld {
        age_limit: XrF32,
        kill_less_than: u32,
    },
    MatchVelocity {
        magnitude: XrF32,
        epsilon: XrF32,
        max_radius: XrF32,
    },
    Move {},
    OrbitLine {
        p: [XrF32; 3],
        axis: [XrF32; 3],
        magnitude: XrF32,
        epsilon: XrF32,
        max_radius: XrF32,
    },
    OrbitPoint {
        center: [XrF32; 3],
        magnitude: XrF32,
        epsilon: XrF32,
        max_radius: XrF32,
    },
    RandomAccel {
        gen_acc: ParticleDomain,
    },
    RandomDisplace {
        gen_disp: ParticleDomain,
    },
    RandomVelocity {
        gen_vel: ParticleDomain,
    },
    Restore {
        time_left: XrF32,
    },
    Sink {
        kill_inside: u32,
        position: ParticleDomain,
    },
    SinkVelocity {
        kill_inside: u32,
        velocity: ParticleDomain,
    },
    Source {
        position: ParticleDomain,
        velocity: ParticleDomain,
        rot: ParticleDomain,
        size: ParticleDomain,
        color: ParticleDomain,
        alpha: XrF32,
        particle_rate: XrF32,
        age: XrF32,
        age_sigma: XrF32,
        parent_vel: [XrF32; 3],
        parent_motion: XrF32,
    },
    SpeedLimit {
        min_speed: XrF32,
        max_speed: XrF32,
    },
    TargetColor {
        color: [XrF32; 3],
        alpha: XrF32,
        scale: XrF32,
        time_from: XrF32,
        time_to: XrF32,
    },
    TargetSize {
        size: [XrF32; 3],
        scale: [XrF32; 3],
    },
    TargetRotate {
        rot: [XrF32; 3],
        scale: XrF32,
    },
    TargetRotateD {
        rot: [XrF32; 3],
        scale: XrF32,
    },
    TargetVelocity {
        velocity: [XrF32; 3],
        scale: XrF32,
    },
    TargetVelocityD {
        velocity: [XrF32; 3],
        scale: XrF32,
    },
    Vortex {
        center: [XrF32; 3],
        axis: [XrF32; 3],
        magnitude: XrF32,
        epsilon: XrF32,
        max_radius: XrF32,
    },
    Turbulence {
        frequency: XrF32,
        octaves: i32,
        magnitude: XrF32,
        epsilon: XrF32,
        offset: [XrF32; 3],
    },
    Scatter {
        center: [XrF32; 3],
        magnitude: XrF32,
        epsilon: XrF32,
        max_radius: XrF32,
    },
}

fn read_action_list(buf: &[u8]) -> Result<Vec<ParticleActionEntry>, String> {
    let mut r = Reader::new(buf);
    let count = r.r_u32()? as usize;
    let mut out = Vec::with_capacity(count);
    for idx in 0..count {
        let outer_t = r.r_u32()?;
        let flags = r.r_u32()?;
        let inner_t = r.r_u32()?;
        if outer_t != inner_t {
            return Err(format!(
                "action #{idx}: outer type {outer_t} != inner type {inner_t}"
            ));
        }
        let kind = match outer_t {
            0 => ParticleActionKind::Avoid {
                position: read_domain(&mut r)?,
                look_ahead: r.r_f32()?,
                magnitude: r.r_f32()?,
                epsilon: r.r_f32()?,
            },
            1 => ParticleActionKind::Bounce {
                position: read_domain(&mut r)?,
                one_minus_friction: r.r_f32()?,
                resilience: r.r_f32()?,
                cutoff_sqr: r.r_f32()?,
            },
            3 => ParticleActionKind::CopyVertexB {
                copy_pos: r.r_u32()?,
            },
            4 => ParticleActionKind::Damping {
                damping: r.r_vec3()?,
                vlow_sqr: r.r_f32()?,
                vhigh_sqr: r.r_f32()?,
            },
            5 => ParticleActionKind::Explosion {
                center: r.r_vec3()?,
                velocity: r.r_f32()?,
                magnitude: r.r_f32()?,
                stdev: r.r_f32()?,
                age: r.r_f32()?,
                epsilon: r.r_f32()?,
            },
            6 => ParticleActionKind::Follow {
                magnitude: r.r_f32()?,
                epsilon: r.r_f32()?,
                max_radius: r.r_f32()?,
            },
            7 => ParticleActionKind::Gravitate {
                magnitude: r.r_f32()?,
                epsilon: r.r_f32()?,
                max_radius: r.r_f32()?,
            },
            8 => ParticleActionKind::Gravity {
                direction: r.r_vec3()?,
            },
            9 => ParticleActionKind::Jet {
                center: r.r_vec3()?,
                acc: read_domain(&mut r)?,
                magnitude: r.r_f32()?,
                epsilon: r.r_f32()?,
                max_radius: r.r_f32()?,
            },
            10 => ParticleActionKind::KillOld {
                age_limit: r.r_f32()?,
                kill_less_than: r.r_u32()?,
            },
            11 => ParticleActionKind::MatchVelocity {
                magnitude: r.r_f32()?,
                epsilon: r.r_f32()?,
                max_radius: r.r_f32()?,
            },
            12 => ParticleActionKind::Move {},
            13 => ParticleActionKind::OrbitLine {
                p: r.r_vec3()?,
                axis: r.r_vec3()?,
                magnitude: r.r_f32()?,
                epsilon: r.r_f32()?,
                max_radius: r.r_f32()?,
            },
            14 => ParticleActionKind::OrbitPoint {
                center: r.r_vec3()?,
                magnitude: r.r_f32()?,
                epsilon: r.r_f32()?,
                max_radius: r.r_f32()?,
            },
            15 => ParticleActionKind::RandomAccel {
                gen_acc: read_domain(&mut r)?,
            },
            16 => ParticleActionKind::RandomDisplace {
                gen_disp: read_domain(&mut r)?,
            },
            17 => ParticleActionKind::RandomVelocity {
                gen_vel: read_domain(&mut r)?,
            },
            18 => ParticleActionKind::Restore {
                time_left: r.r_f32()?,
            },
            19 => ParticleActionKind::Sink {
                kill_inside: r.r_u32()?,
                position: read_domain(&mut r)?,
            },
            20 => ParticleActionKind::SinkVelocity {
                kill_inside: r.r_u32()?,
                velocity: read_domain(&mut r)?,
            },
            21 => ParticleActionKind::Source {
                position: read_domain(&mut r)?,
                velocity: read_domain(&mut r)?,
                rot: read_domain(&mut r)?,
                size: read_domain(&mut r)?,
                color: read_domain(&mut r)?,
                alpha: r.r_f32()?,
                particle_rate: r.r_f32()?,
                age: r.r_f32()?,
                age_sigma: r.r_f32()?,
                parent_vel: r.r_vec3()?,
                parent_motion: r.r_f32()?,
            },
            22 => ParticleActionKind::SpeedLimit {
                min_speed: r.r_f32()?,
                max_speed: r.r_f32()?,
            },
            23 => ParticleActionKind::TargetColor {
                color: r.r_vec3()?,
                alpha: r.r_f32()?,
                scale: r.r_f32()?,
                time_from: r.r_f32()?,
                time_to: r.r_f32()?,
            },
            24 => ParticleActionKind::TargetSize {
                size: r.r_vec3()?,
                scale: r.r_vec3()?,
            },
            25 => ParticleActionKind::TargetRotate {
                rot: r.r_vec3()?,
                scale: r.r_f32()?,
            },
            26 => ParticleActionKind::TargetRotateD {
                rot: r.r_vec3()?,
                scale: r.r_f32()?,
            },
            27 => ParticleActionKind::TargetVelocity {
                velocity: r.r_vec3()?,
                scale: r.r_f32()?,
            },
            28 => ParticleActionKind::TargetVelocityD {
                velocity: r.r_vec3()?,
                scale: r.r_f32()?,
            },
            29 => ParticleActionKind::Vortex {
                center: r.r_vec3()?,
                axis: r.r_vec3()?,
                magnitude: r.r_f32()?,
                epsilon: r.r_f32()?,
                max_radius: r.r_f32()?,
            },
            30 => ParticleActionKind::Turbulence {
                frequency: r.r_f32()?,
                octaves: r.r_i32()?,
                magnitude: r.r_f32()?,
                epsilon: r.r_f32()?,
                offset: r.r_vec3()?,
            },
            31 => ParticleActionKind::Scatter {
                center: r.r_vec3()?,
                magnitude: r.r_f32()?,
                epsilon: r.r_f32()?,
                max_radius: r.r_f32()?,
            },
            other => return Err(format!("action #{idx}: unsupported PActionEnum {other}")),
        };
        out.push(ParticleActionEntry { flags, kind });
    }
    if r.remaining() != 0 {
        return Err(format!("action list has {} trailing bytes", r.remaining()));
    }
    Ok(out)
}

fn write_action_list(w: &mut Writer, actions: &[ParticleActionEntry]) -> Result<(), String> {
    w.w_u32(u32::try_from(actions.len()).map_err(|_| "too many actions".to_string())?);
    for a in actions {
        let type_id: u32 = match &a.kind {
            ParticleActionKind::Avoid { .. } => 0,
            ParticleActionKind::Bounce { .. } => 1,
            ParticleActionKind::CopyVertexB { .. } => 3,
            ParticleActionKind::Damping { .. } => 4,
            ParticleActionKind::Explosion { .. } => 5,
            ParticleActionKind::Follow { .. } => 6,
            ParticleActionKind::Gravitate { .. } => 7,
            ParticleActionKind::Gravity { .. } => 8,
            ParticleActionKind::Jet { .. } => 9,
            ParticleActionKind::KillOld { .. } => 10,
            ParticleActionKind::MatchVelocity { .. } => 11,
            ParticleActionKind::Move {} => 12,
            ParticleActionKind::OrbitLine { .. } => 13,
            ParticleActionKind::OrbitPoint { .. } => 14,
            ParticleActionKind::RandomAccel { .. } => 15,
            ParticleActionKind::RandomDisplace { .. } => 16,
            ParticleActionKind::RandomVelocity { .. } => 17,
            ParticleActionKind::Restore { .. } => 18,
            ParticleActionKind::Sink { .. } => 19,
            ParticleActionKind::SinkVelocity { .. } => 20,
            ParticleActionKind::Source { .. } => 21,
            ParticleActionKind::SpeedLimit { .. } => 22,
            ParticleActionKind::TargetColor { .. } => 23,
            ParticleActionKind::TargetSize { .. } => 24,
            ParticleActionKind::TargetRotate { .. } => 25,
            ParticleActionKind::TargetRotateD { .. } => 26,
            ParticleActionKind::TargetVelocity { .. } => 27,
            ParticleActionKind::TargetVelocityD { .. } => 28,
            ParticleActionKind::Vortex { .. } => 29,
            ParticleActionKind::Turbulence { .. } => 30,
            ParticleActionKind::Scatter { .. } => 31,
        };
        w.w_u32(type_id);
        w.w_u32(a.flags);
        w.w_u32(type_id);
        match &a.kind {
            ParticleActionKind::Avoid {
                position,
                look_ahead,
                magnitude,
                epsilon,
            } => {
                write_domain(w, position)?;
                w.w_f32(*look_ahead);
                w.w_f32(*magnitude);
                w.w_f32(*epsilon);
            }
            ParticleActionKind::Bounce {
                position,
                one_minus_friction,
                resilience,
                cutoff_sqr,
            } => {
                write_domain(w, position)?;
                w.w_f32(*one_minus_friction);
                w.w_f32(*resilience);
                w.w_f32(*cutoff_sqr);
            }
            ParticleActionKind::CopyVertexB { copy_pos } => w.w_u32(*copy_pos),
            ParticleActionKind::Damping {
                damping,
                vlow_sqr,
                vhigh_sqr,
            } => {
                w.w_vec3(*damping);
                w.w_f32(*vlow_sqr);
                w.w_f32(*vhigh_sqr);
            }
            ParticleActionKind::Explosion {
                center,
                velocity,
                magnitude,
                stdev,
                age,
                epsilon,
            } => {
                w.w_vec3(*center);
                w.w_f32(*velocity);
                w.w_f32(*magnitude);
                w.w_f32(*stdev);
                w.w_f32(*age);
                w.w_f32(*epsilon);
            }
            ParticleActionKind::Follow {
                magnitude,
                epsilon,
                max_radius,
            }
            | ParticleActionKind::Gravitate {
                magnitude,
                epsilon,
                max_radius,
            }
            | ParticleActionKind::MatchVelocity {
                magnitude,
                epsilon,
                max_radius,
            } => {
                w.w_f32(*magnitude);
                w.w_f32(*epsilon);
                w.w_f32(*max_radius);
            }
            ParticleActionKind::Gravity { direction } => w.w_vec3(*direction),
            ParticleActionKind::Jet {
                center,
                acc,
                magnitude,
                epsilon,
                max_radius,
            } => {
                w.w_vec3(*center);
                write_domain(w, acc)?;
                w.w_f32(*magnitude);
                w.w_f32(*epsilon);
                w.w_f32(*max_radius);
            }
            ParticleActionKind::KillOld {
                age_limit,
                kill_less_than,
            } => {
                w.w_f32(*age_limit);
                w.w_u32(*kill_less_than);
            }
            ParticleActionKind::Move {} => {}
            ParticleActionKind::OrbitLine {
                p,
                axis,
                magnitude,
                epsilon,
                max_radius,
            } => {
                w.w_vec3(*p);
                w.w_vec3(*axis);
                w.w_f32(*magnitude);
                w.w_f32(*epsilon);
                w.w_f32(*max_radius);
            }
            ParticleActionKind::OrbitPoint {
                center,
                magnitude,
                epsilon,
                max_radius,
            }
            | ParticleActionKind::Scatter {
                center,
                magnitude,
                epsilon,
                max_radius,
            } => {
                w.w_vec3(*center);
                w.w_f32(*magnitude);
                w.w_f32(*epsilon);
                w.w_f32(*max_radius);
            }
            ParticleActionKind::RandomAccel { gen_acc } => write_domain(w, gen_acc)?,
            ParticleActionKind::RandomDisplace { gen_disp } => write_domain(w, gen_disp)?,
            ParticleActionKind::RandomVelocity { gen_vel } => write_domain(w, gen_vel)?,
            ParticleActionKind::Restore { time_left } => w.w_f32(*time_left),
            ParticleActionKind::Sink {
                kill_inside,
                position,
            } => {
                w.w_u32(*kill_inside);
                write_domain(w, position)?;
            }
            ParticleActionKind::SinkVelocity {
                kill_inside,
                velocity,
            } => {
                w.w_u32(*kill_inside);
                write_domain(w, velocity)?;
            }
            ParticleActionKind::Source {
                position,
                velocity,
                rot,
                size,
                color,
                alpha,
                particle_rate,
                age,
                age_sigma,
                parent_vel,
                parent_motion,
            } => {
                write_domain(w, position)?;
                write_domain(w, velocity)?;
                write_domain(w, rot)?;
                write_domain(w, size)?;
                write_domain(w, color)?;
                w.w_f32(*alpha);
                w.w_f32(*particle_rate);
                w.w_f32(*age);
                w.w_f32(*age_sigma);
                w.w_vec3(*parent_vel);
                w.w_f32(*parent_motion);
            }
            ParticleActionKind::SpeedLimit {
                min_speed,
                max_speed,
            } => {
                w.w_f32(*min_speed);
                w.w_f32(*max_speed);
            }
            ParticleActionKind::TargetColor {
                color,
                alpha,
                scale,
                time_from,
                time_to,
            } => {
                w.w_vec3(*color);
                w.w_f32(*alpha);
                w.w_f32(*scale);
                w.w_f32(*time_from);
                w.w_f32(*time_to);
            }
            ParticleActionKind::TargetSize { size, scale } => {
                w.w_vec3(*size);
                w.w_vec3(*scale);
            }
            ParticleActionKind::TargetRotate { rot, scale }
            | ParticleActionKind::TargetRotateD { rot, scale } => {
                w.w_vec3(*rot);
                w.w_f32(*scale);
            }
            ParticleActionKind::TargetVelocity { velocity, scale }
            | ParticleActionKind::TargetVelocityD { velocity, scale } => {
                w.w_vec3(*velocity);
                w.w_f32(*scale);
            }
            ParticleActionKind::Vortex {
                center,
                axis,
                magnitude,
                epsilon,
                max_radius,
            } => {
                w.w_vec3(*center);
                w.w_vec3(*axis);
                w.w_f32(*magnitude);
                w.w_f32(*epsilon);
                w.w_f32(*max_radius);
            }
            ParticleActionKind::Turbulence {
                frequency,
                octaves,
                magnitude,
                epsilon,
                offset,
            } => {
                w.w_f32(*frequency);
                w.w_i32(*octaves);
                w.w_f32(*magnitude);
                w.w_f32(*epsilon);
                w.w_vec3(*offset);
            }
        }
    }
    Ok(())
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct ParticleGroupEntry {
    pub version: u16,
    pub name: String,
    pub flags: u32,
    #[serde(default)]
    pub effects: Vec<GroupEffectItem>,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub time_limit: Option<XrF32>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct GroupEffectItem {
    pub effect_name: String,
    pub on_play_child: String,
    pub on_birth_child: String,
    pub on_dead_child: String,
    pub time0: XrF32,
    pub time1: XrF32,
    pub flags: u32,
}

const DEFAULT_PED_ORDER: &[u32] = &[
    PED_CHUNK_VERSION,
    PED_CHUNK_NAME,
    PED_CHUNK_EFFECTDATA,
    PED_CHUNK_ACTIONLIST,
    PED_CHUNK_FLAGS,
    PED_CHUNK_SPRITE,
    PED_CHUNK_FRAME,
    PED_CHUNK_TIMELIMIT,
    PED_CHUNK_TIMELIMIT2,
    PED_CHUNK_SOURCETEXT,
    PED_CHUNK_COLLISION,
    PED_CHUNK_VEL_SCALE,
    PED_CHUNK_ALIGN_TO_PATH,
    PED_CHUNK_EDATA,
];

pub fn unpack_particles(bytes: &[u8]) -> Result<ParticlesDoc, String> {
    let top = parse_chunks(bytes)?;
    let mut version = None;
    let mut first_gen_hex = None;
    let mut effects = Vec::new();
    let mut groups = Vec::new();

    for (cid, payload) in top {
        match cid {
            PS_CHUNK_VERSION => {
                let mut r = Reader::new(payload);
                version = Some(r.r_u16()?);
            }
            PS_CHUNK_FIRSTGEN => {
                first_gen_hex = Some(hex_encode(payload));
            }
            PS_CHUNK_SECONDGEN => {
                for (idx, eb) in parse_chunks(payload)? {
                    let e = parse_particle_effect(eb)
                        .map_err(|err| format!("particles effect #{idx}: {err}"))?;
                    effects.push(e);
                }
            }
            PS_CHUNK_THIRDGEN => {
                for (idx, gb) in parse_chunks(payload)? {
                    let g = parse_particle_group(gb)
                        .map_err(|err| format!("particles group #{idx}: {err}"))?;
                    groups.push(g);
                }
            }
            other => {
                return Err(format!("particles: unexpected top-level chunk 0x{other:04x}"));
            }
        }
    }

    let version = version.ok_or_else(|| "particles: missing VERSION chunk (0x0001)".to_string())?;
    Ok(ParticlesDoc {
        format: XrRegistryKind::Particles,
        schema_version: 1,
        version,
        first_gen_hex,
        effects,
        groups,
    })
}

fn parse_particle_effect(buf: &[u8]) -> Result<ParticleEffectEntry, String> {
    let sub = parse_chunks(buf)?;
    let mut version = 1u16;
    let mut name = String::new();
    let mut max_particles = 0u32;
    let mut flags = 0u32;
    let mut actions = Vec::new();
    let mut sprite = None;
    let mut frame = None;
    let mut time_limit = None;
    let mut time_limit2 = None;
    let mut source_text = None;
    let mut collision = None;
    let mut velocity_scale = None;
    let mut align_to_path = None;
    let mut editor_data_hex = None;

    let mut order = Vec::with_capacity(sub.len());
    for (sc, sb) in sub {
        order.push(sc);
        let mut r = Reader::new(sb);
        match sc {
            PED_CHUNK_VERSION => version = r.r_u16()?,
            PED_CHUNK_NAME => name = r.r_stringz()?,
            PED_CHUNK_EFFECTDATA => max_particles = r.r_u32()?,
            PED_CHUNK_ACTIONLIST => {
                actions = read_action_list(sb)?;
                r.pos = sb.len();
            }
            PED_CHUNK_FLAGS => flags = r.r_u32()?,
            PED_CHUNK_SPRITE => {
                sprite = Some(SpriteDef {
                    shader: r.r_stringz()?,
                    texture: r.r_stringz()?,
                });
            }
            PED_CHUNK_FRAME => {
                frame = Some(FrameDef {
                    tex_size: r.r_vec2()?,
                    reserved: r.r_vec2()?,
                    dim_x: r.r_i32()?,
                    frame_count: r.r_i32()?,
                    speed: r.r_f32()?,
                });
            }
            PED_CHUNK_TIMELIMIT => time_limit = Some(r.r_f32()?),
            PED_CHUNK_TIMELIMIT2 => time_limit2 = Some(r.r_f32()?),
            PED_CHUNK_SOURCETEXT => source_text = Some(r.r_stringz()?),
            PED_CHUNK_COLLISION => {
                collision = Some(CollisionDef {
                    one_minus_friction: r.r_f32()?,
                    resilience: r.r_f32()?,
                    sqr_cutoff: r.r_f32()?,
                });
            }
            PED_CHUNK_VEL_SCALE => velocity_scale = Some(r.r_vec3()?),
            PED_CHUNK_ALIGN_TO_PATH => align_to_path = Some(r.r_vec3()?),
            PED_CHUNK_EDATA => {
                editor_data_hex = Some(hex_encode(sb));
                r.pos = sb.len();
            }
            other => return Err(format!("unexpected PED sub-chunk 0x{other:04x}")),
        }
        if r.remaining() != 0 {
            return Err(format!(
                "PED sub-chunk 0x{sc:04x} has {} trailing bytes",
                r.remaining()
            ));
        }
    }

    let canonical_present: Vec<u32> = DEFAULT_PED_ORDER
        .iter()
        .copied()
        .filter(|id| order.contains(id))
        .collect();
    let chunk_order = if order == canonical_present {
        Vec::new()
    } else {
        order
    };

    Ok(ParticleEffectEntry {
        version,
        name,
        max_particles,
        flags,
        actions,
        sprite,
        frame,
        time_limit,
        time_limit2,
        source_text,
        collision,
        velocity_scale,
        align_to_path,
        editor_data_hex,
        chunk_order,
    })
}

fn parse_particle_group(buf: &[u8]) -> Result<ParticleGroupEntry, String> {
    let mut version = 3u16;
    let mut name = String::new();
    let mut flags = 0u32;
    let mut effects = Vec::new();
    let mut time_limit = None;

    for (sc, sb) in parse_chunks(buf)? {
        let mut r = Reader::new(sb);
        match sc {
            PGD_CHUNK_VERSION => version = r.r_u16()?,
            PGD_CHUNK_NAME => name = r.r_stringz()?,
            PGD_CHUNK_FLAGS => flags = r.r_u32()?,
            PGD_CHUNK_EFFECTS => {
                let count = r.r_u32()? as usize;
                effects.reserve(count);
                for _ in 0..count {
                    effects.push(GroupEffectItem {
                        effect_name: r.r_stringz()?,
                        on_play_child: r.r_stringz()?,
                        on_birth_child: r.r_stringz()?,
                        on_dead_child: r.r_stringz()?,
                        time0: r.r_f32()?,
                        time1: r.r_f32()?,
                        flags: r.r_u32()?,
                    });
                }
            }
            PGD_CHUNK_TIME_LIMIT => time_limit = Some(r.r_f32()?),
            other => return Err(format!("unexpected PGD sub-chunk 0x{other:04x}")),
        }
        if r.remaining() != 0 {
            return Err(format!(
                "PGD sub-chunk 0x{sc:04x} has {} trailing bytes",
                r.remaining()
            ));
        }
    }

    Ok(ParticleGroupEntry {
        version,
        name,
        flags,
        effects,
        time_limit,
    })
}

pub fn pack_particles(doc: &ParticlesDoc) -> Result<Vec<u8>, String> {
    let mut top = Writer::new();

    let mut ver = Writer::new();
    ver.w_u16(doc.version);
    top.w_chunk(PS_CHUNK_VERSION, &ver.finish())?;

    if let Some(hex) = &doc.first_gen_hex {
        top.w_chunk(PS_CHUNK_FIRSTGEN, &hex_decode(hex)?)?;
    }

    let mut second = Writer::new();
    for (idx, e) in doc.effects.iter().enumerate() {
        let mut ew = Writer::new();
        let order: &[u32] = if e.chunk_order.is_empty() {
            DEFAULT_PED_ORDER
        } else {
            &e.chunk_order
        };
        for &sc in order {
            match sc {
                PED_CHUNK_VERSION => {
                    let mut c = Writer::new();
                    c.w_u16(e.version);
                    ew.w_chunk(sc, &c.finish())?;
                }
                PED_CHUNK_NAME => {
                    let mut c = Writer::new();
                    c.w_stringz(&e.name)?;
                    ew.w_chunk(sc, &c.finish())?;
                }
                PED_CHUNK_EFFECTDATA => {
                    let mut c = Writer::new();
                    c.w_u32(e.max_particles);
                    ew.w_chunk(sc, &c.finish())?;
                }
                PED_CHUNK_ACTIONLIST => {
                    let mut c = Writer::new();
                    write_action_list(&mut c, &e.actions)
                        .map_err(|err| format!("particles effect #{idx} ('{}'): {err}", e.name))?;
                    ew.w_chunk(sc, &c.finish())?;
                }
                PED_CHUNK_FLAGS => {
                    let mut c = Writer::new();
                    c.w_u32(e.flags);
                    ew.w_chunk(sc, &c.finish())?;
                }
                PED_CHUNK_SPRITE => {
                    if let Some(sp) = &e.sprite {
                        let mut c = Writer::new();
                        c.w_stringz(&sp.shader)?;
                        c.w_stringz(&sp.texture)?;
                        ew.w_chunk(sc, &c.finish())?;
                    }
                }
                PED_CHUNK_FRAME => {
                    if let Some(fr) = &e.frame {
                        let mut c = Writer::new();
                        c.w_vec2(fr.tex_size);
                        c.w_vec2(fr.reserved);
                        c.w_i32(fr.dim_x);
                        c.w_i32(fr.frame_count);
                        c.w_f32(fr.speed);
                        ew.w_chunk(sc, &c.finish())?;
                    }
                }
                PED_CHUNK_TIMELIMIT => {
                    if let Some(tl) = e.time_limit {
                        let mut c = Writer::new();
                        c.w_f32(tl);
                        ew.w_chunk(sc, &c.finish())?;
                    }
                }
                PED_CHUNK_TIMELIMIT2 => {
                    if let Some(tl2) = e.time_limit2 {
                        let mut c = Writer::new();
                        c.w_f32(tl2);
                        ew.w_chunk(sc, &c.finish())?;
                    }
                }
                PED_CHUNK_SOURCETEXT => {
                    if let Some(st) = &e.source_text {
                        let mut c = Writer::new();
                        c.w_stringz(st)?;
                        ew.w_chunk(sc, &c.finish())?;
                    }
                }
                PED_CHUNK_COLLISION => {
                    if let Some(col) = &e.collision {
                        let mut c = Writer::new();
                        c.w_f32(col.one_minus_friction);
                        c.w_f32(col.resilience);
                        c.w_f32(col.sqr_cutoff);
                        ew.w_chunk(sc, &c.finish())?;
                    }
                }
                PED_CHUNK_VEL_SCALE => {
                    if let Some(vs) = e.velocity_scale {
                        let mut c = Writer::new();
                        c.w_vec3(vs);
                        ew.w_chunk(sc, &c.finish())?;
                    }
                }
                PED_CHUNK_ALIGN_TO_PATH => {
                    if let Some(ap) = e.align_to_path {
                        let mut c = Writer::new();
                        c.w_vec3(ap);
                        ew.w_chunk(sc, &c.finish())?;
                    }
                }
                PED_CHUNK_EDATA => {
                    if let Some(hex) = &e.editor_data_hex {
                        ew.w_chunk(sc, &hex_decode(hex)?)?;
                    }
                }
                other => {
                    return Err(format!(
                        "particles effect #{idx}: unsupported chunk 0x{other:04x}"
                    ));
                }
            }
        }
        second.w_chunk(idx as u32, &ew.finish())?;
    }
    top.w_chunk(PS_CHUNK_SECONDGEN, &second.finish())?;

    let mut third = Writer::new();
    for (idx, g) in doc.groups.iter().enumerate() {
        let mut gw = Writer::new();

        let mut c1 = Writer::new();
        c1.w_u16(g.version);
        gw.w_chunk(PGD_CHUNK_VERSION, &c1.finish())?;

        let mut c2 = Writer::new();
        c2.w_stringz(&g.name)?;
        gw.w_chunk(PGD_CHUNK_NAME, &c2.finish())?;

        let mut c3 = Writer::new();
        c3.w_u32(g.flags);
        gw.w_chunk(PGD_CHUNK_FLAGS, &c3.finish())?;

        let mut c4 = Writer::new();
        c4.w_u32(u32::try_from(g.effects.len()).map_err(|_| "too many group effects".to_string())?);
        for it in &g.effects {
            c4.w_stringz(&it.effect_name)?;
            c4.w_stringz(&it.on_play_child)?;
            c4.w_stringz(&it.on_birth_child)?;
            c4.w_stringz(&it.on_dead_child)?;
            c4.w_f32(it.time0);
            c4.w_f32(it.time1);
            c4.w_u32(it.flags);
        }
        gw.w_chunk(PGD_CHUNK_EFFECTS, &c4.finish())?;

        if let Some(tl) = g.time_limit {
            let mut c5 = Writer::new();
            c5.w_f32(tl);
            gw.w_chunk(PGD_CHUNK_TIME_LIMIT, &c5.finish())?;
        }

        third.w_chunk(idx as u32, &gw.finish())?;
    }
    top.w_chunk(PS_CHUNK_THIRDGEN, &third.finish())?;

    Ok(top.finish())
}

// =============================================================================================
// Format 3: senvironment.xr (SoundEnvironment_LIB)
// =============================================================================================

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct SoundEnvDoc {
    pub format: XrRegistryKind,
    pub schema_version: u32,
    #[serde(default)]
    pub environments: Vec<SoundEnvEntry>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
pub struct SoundEnvEntry {
    pub version: u32,
    pub name: String,
    pub room: XrF32,
    pub room_hf: XrF32,
    pub room_rolloff_factor: XrF32,
    pub decay_time: XrF32,
    pub decay_hf_ratio: XrF32,
    pub reflections: XrF32,
    pub reflections_delay: XrF32,
    pub reverb: XrF32,
    pub reverb_delay: XrF32,
    pub environment_size: XrF32,
    pub environment_diffusion: XrF32,
    pub air_absorption_hf: XrF32,
    #[serde(skip_serializing_if = "Option::is_none")]
    pub environment: Option<u32>,
}

pub fn unpack_senvironment(bytes: &[u8]) -> Result<SoundEnvDoc, String> {
    let mut environments = Vec::new();
    for (idx, payload) in parse_chunks(bytes)? {
        let mut r = Reader::new(payload);
        let version = r.r_u32()?;
        if version < 3 {
            return Err(format!(
                "senvironment #{idx}: unsupported version {version} (expected >= 3)"
            ));
        }
        let name = r.r_stringz()?;
        let room = r.r_f32()?;
        let room_hf = r.r_f32()?;
        let room_rolloff_factor = r.r_f32()?;
        let decay_time = r.r_f32()?;
        let decay_hf_ratio = r.r_f32()?;
        let reflections = r.r_f32()?;
        let reflections_delay = r.r_f32()?;
        let reverb = r.r_f32()?;
        let reverb_delay = r.r_f32()?;
        let environment_size = r.r_f32()?;
        let environment_diffusion = r.r_f32()?;
        let air_absorption_hf = r.r_f32()?;
        let environment = if version >= 4 { Some(r.r_u32()?) } else { None };
        if r.remaining() != 0 {
            return Err(format!(
                "senvironment #{idx}: {} trailing bytes",
                r.remaining()
            ));
        }
        environments.push(SoundEnvEntry {
            version,
            name,
            room,
            room_hf,
            room_rolloff_factor,
            decay_time,
            decay_hf_ratio,
            reflections,
            reflections_delay,
            reverb,
            reverb_delay,
            environment_size,
            environment_diffusion,
            air_absorption_hf,
            environment,
        });
    }
    Ok(SoundEnvDoc {
        format: XrRegistryKind::Senvironment,
        schema_version: 1,
        environments,
    })
}

pub fn pack_senvironment(doc: &SoundEnvDoc) -> Result<Vec<u8>, String> {
    let mut top = Writer::new();
    for (idx, e) in doc.environments.iter().enumerate() {
        let mut w = Writer::new();
        w.w_u32(e.version);
        w.w_stringz(&e.name)?;
        w.w_f32(e.room);
        w.w_f32(e.room_hf);
        w.w_f32(e.room_rolloff_factor);
        w.w_f32(e.decay_time);
        w.w_f32(e.decay_hf_ratio);
        w.w_f32(e.reflections);
        w.w_f32(e.reflections_delay);
        w.w_f32(e.reverb);
        w.w_f32(e.reverb_delay);
        w.w_f32(e.environment_size);
        w.w_f32(e.environment_diffusion);
        w.w_f32(e.air_absorption_hf);
        if e.version >= 4 {
            w.w_u32(e.environment.unwrap_or(0));
        }
        top.w_chunk(idx as u32, &w.finish())?;
    }
    Ok(top.finish())
}

// =============================================================================================
// CLI entrypoints
// =============================================================================================

fn resolve_path(cwd: &Path, p: &Path) -> PathBuf {
    if p.is_absolute() {
        p.to_path_buf()
    } else {
        cwd.join(p)
    }
}

pub fn run_unpack_xr(cwd: &Path, args: &PakUnpackXrArgs) -> Report {
    let input = resolve_path(cwd, &args.input);
    let output = args
        .output
        .as_ref()
        .map(|p| resolve_path(cwd, p))
        .unwrap_or_else(|| input.with_extension("toml"));

    let bytes = match fs::read(&input) {
        Ok(b) => b,
        Err(e) => {
            return Report::usage(
                "pak unpack-xr",
                format!("cannot read '{}': {e}", input.display()),
            );
        }
    };

    let kind = match XrRegistryKind::from_arg(args.kind) {
        Some(k) => k,
        None => match XrRegistryKind::detect(&input, &bytes) {
            Ok(k) => k,
            Err(e) => return Report::usage("pak unpack-xr", e),
        },
    };

    let (toml_text, item_counts) = match kind {
        XrRegistryKind::Gamemtl => {
            let doc = match unpack_gamemtl(&bytes) {
                Ok(d) => d,
                Err(e) => {
                    let mut r = Report::new("pak unpack-xr");
                    r.fail(EXIT_FAILURE, e);
                    return r;
                }
            };
            let counts = (doc.materials.len(), doc.pairs.len());
            match toml::to_string_pretty(&doc) {
                Ok(t) => (t, counts),
                Err(e) => {
                    let mut r = Report::new("pak unpack-xr");
                    r.fail(EXIT_FAILURE, format!("TOML serialize failed: {e}"));
                    return r;
                }
            }
        }
        XrRegistryKind::Particles => {
            let doc = match unpack_particles(&bytes) {
                Ok(d) => d,
                Err(e) => {
                    let mut r = Report::new("pak unpack-xr");
                    r.fail(EXIT_FAILURE, e);
                    return r;
                }
            };
            let counts = (doc.effects.len(), doc.groups.len());
            match toml::to_string_pretty(&doc) {
                Ok(t) => (t, counts),
                Err(e) => {
                    let mut r = Report::new("pak unpack-xr");
                    r.fail(EXIT_FAILURE, format!("TOML serialize failed: {e}"));
                    return r;
                }
            }
        }
        XrRegistryKind::Senvironment => {
            let doc = match unpack_senvironment(&bytes) {
                Ok(d) => d,
                Err(e) => {
                    let mut r = Report::new("pak unpack-xr");
                    r.fail(EXIT_FAILURE, e);
                    return r;
                }
            };
            let counts = (doc.environments.len(), 0usize);
            match toml::to_string_pretty(&doc) {
                Ok(t) => (t, counts),
                Err(e) => {
                    let mut r = Report::new("pak unpack-xr");
                    r.fail(EXIT_FAILURE, format!("TOML serialize failed: {e}"));
                    return r;
                }
            }
        }
        XrRegistryKind::Lanims => {
            return Report::usage(
                "pak unpack-xr",
                "lanims.xr codec scaffold is registered but not yet implemented",
            );
        }
    };

    if let Some(parent) = output.parent()
        && !parent.as_os_str().is_empty()
        && let Err(e) = fs::create_dir_all(parent)
    {
        let mut r = Report::new("pak unpack-xr");
        r.fail(
            EXIT_FAILURE,
            format!("cannot create '{}': {e}", parent.display()),
        );
        return r;
    }

    if let Err(e) = fs::write(&output, toml_text.as_bytes()) {
        let mut r = Report::new("pak unpack-xr");
        r.fail(
            EXIT_FAILURE,
            format!("cannot write '{}': {e}", output.display()),
        );
        return r;
    }

    let mut report = Report::new("pak unpack-xr");
    report.set("input", input.display().to_string());
    report.set("output", output.display().to_string());
    report.set("format", format!("{kind:?}").to_ascii_lowercase());
    report.set("input_bytes", bytes.len());
    report.set("output_bytes", toml_text.len());
    report.set("primary_count", item_counts.0);
    report.set("secondary_count", item_counts.1);
    report
}

pub fn run_pack_xr(cwd: &Path, args: &PakPackXrArgs) -> Report {
    let input = resolve_path(cwd, &args.input);
    let output = args
        .output
        .as_ref()
        .map(|p| resolve_path(cwd, p))
        .unwrap_or_else(|| input.with_extension("xr"));

    let text = match fs::read_to_string(&input) {
        Ok(t) => t,
        Err(e) => {
            return Report::usage(
                "pak pack-xr",
                format!("cannot read '{}': {e}", input.display()),
            );
        }
    };

    let header: FormatHeader = match toml::from_str(&text) {
        Ok(h) => h,
        Err(e) => {
            let mut r = Report::new("pak pack-xr");
            r.fail(EXIT_FAILURE, format!("invalid TOML header: {e}"));
            return r;
        }
    };

    let bytes = match header.format {
        XrRegistryKind::Gamemtl => {
            let doc: GameMtlDoc = match toml::from_str(&text) {
                Ok(d) => d,
                Err(e) => {
                    let mut r = Report::new("pak pack-xr");
                    r.fail(EXIT_FAILURE, format!("invalid gamemtl TOML: {e}"));
                    return r;
                }
            };
            match pack_gamemtl(&doc) {
                Ok(b) => b,
                Err(e) => {
                    let mut r = Report::new("pak pack-xr");
                    r.fail(EXIT_FAILURE, e);
                    return r;
                }
            }
        }
        XrRegistryKind::Particles => {
            let doc: ParticlesDoc = match toml::from_str(&text) {
                Ok(d) => d,
                Err(e) => {
                    let mut r = Report::new("pak pack-xr");
                    r.fail(EXIT_FAILURE, format!("invalid particles TOML: {e}"));
                    return r;
                }
            };
            match pack_particles(&doc) {
                Ok(b) => b,
                Err(e) => {
                    let mut r = Report::new("pak pack-xr");
                    r.fail(EXIT_FAILURE, e);
                    return r;
                }
            }
        }
        XrRegistryKind::Senvironment => {
            let doc: SoundEnvDoc = match toml::from_str(&text) {
                Ok(d) => d,
                Err(e) => {
                    let mut r = Report::new("pak pack-xr");
                    r.fail(EXIT_FAILURE, format!("invalid senvironment TOML: {e}"));
                    return r;
                }
            };
            match pack_senvironment(&doc) {
                Ok(b) => b,
                Err(e) => {
                    let mut r = Report::new("pak pack-xr");
                    r.fail(EXIT_FAILURE, e);
                    return r;
                }
            }
        }
        XrRegistryKind::Lanims => {
            return Report::usage(
                "pak pack-xr",
                "lanims.xr codec scaffold is registered but not yet implemented",
            );
        }
    };

    if let Some(parent) = output.parent()
        && !parent.as_os_str().is_empty()
        && let Err(e) = fs::create_dir_all(parent)
    {
        let mut r = Report::new("pak pack-xr");
        r.fail(
            EXIT_FAILURE,
            format!("cannot create '{}': {e}", parent.display()),
        );
        return r;
    }

    if let Err(e) = fs::write(&output, &bytes) {
        let mut r = Report::new("pak pack-xr");
        r.fail(
            EXIT_FAILURE,
            format!("cannot write '{}': {e}", output.display()),
        );
        return r;
    }

    let mut report = Report::new("pak pack-xr");
    report.set("input", input.display().to_string());
    report.set("output", output.display().to_string());
    report.set("format", format!("{:?}", header.format).to_ascii_lowercase());
    report.set("input_bytes", text.len());
    report.set("output_bytes", bytes.len());
    report
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn cp1251_cyrillic_roundtrip() {
        let sample = "Бетонная стена — тест Ёжик №1";
        let encoded = utf8_to_cp1251(sample).unwrap();
        assert_eq!(cp1251_to_utf8(&encoded), sample);
    }

    #[test]
    fn xrf32_preserves_special_bits() {
        for bits in [
            0.0f32.to_bits(),
            0x8000_0000u32, // -0.0f
            0.1f32.to_bits(),
            1.49f32.to_bits(),
            f32::INFINITY.to_bits(),
            f32::NEG_INFINITY.to_bits(),
            0x7fc0_1234u32, // payload NaN
        ] {
            #[derive(Serialize, Deserialize)]
            struct Wrap {
                v: XrF32,
            }
            let text = toml::to_string(&Wrap { v: XrF32(bits) }).unwrap();
            let back: Wrap = toml::from_str(&text).unwrap();
            assert_eq!(back.v.0, bits, "bits mismatch for 0x{bits:08x} ({text})");
        }
    }

    #[test]
    fn gamemtl_byte_exact_roundtrip() {
        let doc = GameMtlDoc {
            format: XrRegistryKind::Gamemtl,
            schema_version: 1,
            version: 1,
            material_autoinc: 2,
            pair_autoinc: 1,
            materials: vec![
                MaterialEntry {
                    id: 0,
                    name: "default".into(),
                    desc: Some("Базовый материал".into()),
                    flags: 0x2000_0004,
                    friction: XrF32(1.0f32.to_bits()),
                    damping: XrF32(1.0f32.to_bits()),
                    spring: XrF32(1.0f32.to_bits()),
                    bounce_start_velocity: XrF32(0),
                    bouncing: XrF32(0.1f32.to_bits()),
                    shoot_factor: XrF32(0.25f32.to_bits()),
                    bounce_damage_factor: XrF32(1.0f32.to_bits()),
                    vis_transparency_factor: XrF32(0.0f32.to_bits()),
                    snd_occlusion_factor: XrF32(0.5f32.to_bits()),
                    shoot_factor_mp: Some(XrF32(0.25f32.to_bits())),
                    flotation_factor: Some(XrF32(1.0f32.to_bits())),
                    injurious_speed: Some(XrF32(0.0f32.to_bits())),
                    density_factor: Some(XrF32(1000.0f32.to_bits())),
                    acoustics: None,
                    chunk_order: Vec::new(),
                },
                MaterialEntry {
                    id: 1,
                    name: "materials\\concrete".into(),
                    desc: Some("Бетон".into()),
                    flags: 0x0000_0004,
                    friction: XrF32(0.8f32.to_bits()),
                    damping: XrF32(0.9f32.to_bits()),
                    spring: XrF32(1.2f32.to_bits()),
                    bounce_start_velocity: XrF32(0.5f32.to_bits()),
                    bouncing: XrF32(0.2f32.to_bits()),
                    shoot_factor: XrF32(0.1f32.to_bits()),
                    bounce_damage_factor: XrF32(1.5f32.to_bits()),
                    vis_transparency_factor: XrF32(0.0f32.to_bits()),
                    snd_occlusion_factor: XrF32(0.8f32.to_bits()),
                    shoot_factor_mp: Some(XrF32(0.1f32.to_bits())),
                    flotation_factor: Some(XrF32(1.0f32.to_bits())),
                    injurious_speed: Some(XrF32(0.0f32.to_bits())),
                    density_factor: Some(XrF32(2400.0f32.to_bits())),
                    acoustics: Some(AcousticsDef {
                        absorption: [
                            XrF32(0.05f32.to_bits()),
                            XrF32(0.07f32.to_bits()),
                            XrF32(0.08f32.to_bits()),
                        ],
                        scattering: XrF32(0.05f32.to_bits()),
                        transmission: [
                            XrF32(0.015f32.to_bits()),
                            XrF32(0.002f32.to_bits()),
                            XrF32(0.001f32.to_bits()),
                        ],
                    }),
                    chunk_order: Vec::new(),
                },
            ],
            pairs: vec![MaterialPairEntry {
                mtl0: 0,
                mtl1: 1,
                id: 0,
                id_parent: -1,
                own_props: 0x7e,
                breaking_sounds: vec!["material\\glass\\break1".into()],
                step_sounds: vec!["material\\concrete\\step1".into(), "material\\concrete\\step2".into()],
                collide_sounds: vec!["material\\concrete\\hit1".into()],
                collide_particles: vec!["hit_fx\\hit_concrete_01".into()],
                collide_marks: vec!["wm\\wm_bullet_concrete".into()],
            }],
        };

        let bin1 = pack_gamemtl(&doc).unwrap();
        let unpacked = unpack_gamemtl(&bin1).unwrap();
        let text = toml::to_string_pretty(&unpacked).unwrap();
        let reparsed: GameMtlDoc = toml::from_str(&text).unwrap();
        let bin2 = pack_gamemtl(&reparsed).unwrap();
        assert_eq!(bin1, bin2);
    }

    #[test]
    fn particles_byte_exact_roundtrip() {
        let dom = ParticleDomain {
            kind: "sphere".into(),
            p1: [XrF32(0), XrF32(1.0f32.to_bits()), XrF32(0)],
            p2: [XrF32(0), XrF32(0), XrF32(0)],
            u: [XrF32(0), XrF32(0), XrF32(0)],
            v: [XrF32(0), XrF32(0), XrF32(0)],
            radius1: XrF32(0.5f32.to_bits()),
            radius2: XrF32(0.0f32.to_bits()),
            radius1_sqr: XrF32(0.25f32.to_bits()),
            radius2_sqr: XrF32(0.0f32.to_bits()),
        };
        let doc = ParticlesDoc {
            format: XrRegistryKind::Particles,
            schema_version: 1,
            version: 1,
            first_gen_hex: None,
            effects: vec![ParticleEffectEntry {
                version: 1,
                name: "test\\spark".into(),
                max_particles: 32,
                flags: 0x0001_0001,
                actions: vec![
                    ParticleActionEntry {
                        flags: 2,
                        kind: ParticleActionKind::Source {
                            position: dom.clone(),
                            velocity: dom.clone(),
                            rot: dom.clone(),
                            size: dom.clone(),
                            color: dom.clone(),
                            alpha: XrF32(1.0f32.to_bits()),
                            particle_rate: XrF32(10.0f32.to_bits()),
                            age: XrF32(0x8000_0000), // -0.0f
                            age_sigma: XrF32(0),
                            parent_vel: [XrF32(0), XrF32(0), XrF32(0)],
                            parent_motion: XrF32(0.5f32.to_bits()),
                        },
                    },
                    ParticleActionEntry {
                        flags: 0,
                        kind: ParticleActionKind::Turbulence {
                            frequency: XrF32(2.0f32.to_bits()),
                            octaves: 3,
                            magnitude: XrF32(1.5f32.to_bits()),
                            epsilon: XrF32(0.01f32.to_bits()),
                            offset: [XrF32(0), XrF32(0), XrF32(0)],
                        },
                    },
                    ParticleActionEntry {
                        flags: 0,
                        kind: ParticleActionKind::Move {},
                    },
                ],
                sprite: Some(SpriteDef {
                    shader: "effects\\glow".into(),
                    texture: "fx\\fx_spark".into(),
                }),
                frame: Some(FrameDef {
                    tex_size: [XrF32(0.25f32.to_bits()), XrF32(0.25f32.to_bits())],
                    reserved: [XrF32(0), XrF32(0)],
                    dim_x: 4,
                    frame_count: 16,
                    speed: XrF32(24.0f32.to_bits()),
                }),
                time_limit: Some(XrF32(1.5f32.to_bits())),
                time_limit2: None,
                source_text: None,
                collision: Some(CollisionDef {
                    one_minus_friction: XrF32(0.9f32.to_bits()),
                    resilience: XrF32(0.3f32.to_bits()),
                    sqr_cutoff: XrF32(0.01f32.to_bits()),
                }),
                velocity_scale: Some([
                    XrF32(1.0f32.to_bits()),
                    XrF32(1.0f32.to_bits()),
                    XrF32(2.0f32.to_bits()),
                ]),
                align_to_path: None,
                editor_data_hex: Some("deadbeef01020304".into()),
                chunk_order: Vec::new(),
            }],
            groups: vec![ParticleGroupEntry {
                version: 3,
                name: "test\\group".into(),
                flags: 0,
                effects: vec![GroupEffectItem {
                    effect_name: "test\\spark".into(),
                    on_play_child: String::new(),
                    on_birth_child: String::new(),
                    on_dead_child: String::new(),
                    time0: XrF32(0),
                    time1: XrF32(1.0f32.to_bits()),
                    flags: 4,
                }],
                time_limit: Some(XrF32(1.0f32.to_bits())),
            }],
        };

        let bin1 = pack_particles(&doc).unwrap();
        let unpacked = unpack_particles(&bin1).unwrap();
        let text = toml::to_string_pretty(&unpacked).unwrap();
        let reparsed: ParticlesDoc = toml::from_str(&text).unwrap();
        let bin2 = pack_particles(&reparsed).unwrap();
        assert_eq!(bin1, bin2);
    }

    #[test]
    fn senvironment_byte_exact_roundtrip() {
        let doc = SoundEnvDoc {
            format: XrRegistryKind::Senvironment,
            schema_version: 1,
            environments: vec![SoundEnvEntry {
                version: 4,
                name: "indoor_room".into(),
                room: XrF32((-1000.0f32).to_bits()),
                room_hf: XrF32((-100.0f32).to_bits()),
                room_rolloff_factor: XrF32(0),
                decay_time: XrF32(1.49f32.to_bits()),
                decay_hf_ratio: XrF32(0.83f32.to_bits()),
                reflections: XrF32((-2602.0f32).to_bits()),
                reflections_delay: XrF32(0.007f32.to_bits()),
                reverb: XrF32(200.0f32.to_bits()),
                reverb_delay: XrF32(0.011f32.to_bits()),
                environment_size: XrF32(7.5f32.to_bits()),
                environment_diffusion: XrF32(1.0f32.to_bits()),
                air_absorption_hf: XrF32((-5.0f32).to_bits()),
                environment: Some(1),
            }],
        };
        let bin1 = pack_senvironment(&doc).unwrap();
        let unpacked = unpack_senvironment(&bin1).unwrap();
        let text = toml::to_string_pretty(&unpacked).unwrap();
        let reparsed: SoundEnvDoc = toml::from_str(&text).unwrap();
        let bin2 = pack_senvironment(&reparsed).unwrap();
        assert_eq!(bin1, bin2);
    }

    #[test]
    fn rejects_compressed_and_truncated_chunks() {
        let compressed = [0x01, 0x00, 0x00, 0x80, 0x00, 0x00, 0x00, 0x00];
        assert!(parse_chunks(&compressed).is_err());

        let truncated = [0x00, 0x10, 0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0xaa];
        assert!(parse_chunks(&truncated).is_err());
    }

    #[test]
    fn pack_xr_rejects_unknown_lanims_scaffold() {
        let dir = std::env::temp_dir().join("xr_dev_lanims_scaffold_test");
        let _ = fs::create_dir_all(&dir);
        let p = dir.join("lanims.toml");
        fs::write(&p, "format = \"lanims\"\nschema_version = 1\n").unwrap();
        let rep = run_pack_xr(
            &dir,
            &PakPackXrArgs {
                input: p.clone(),
                output: None,
            },
        );
        assert_eq!(rep.exit_code, 2);
        let _ = fs::remove_file(&p);
        let _ = fs::remove_dir(&dir);
    }

    fn build_single_material_gamemtl(subchunks: &[(u32, Vec<u8>)]) -> Vec<u8> {
        let mut mat = Writer::new();
        for (id, payload) in subchunks {
            mat.w_chunk(*id, payload).unwrap();
        }
        let mut mtls = Writer::new();
        mtls.w_chunk(0, &mat.finish()).unwrap();

        let mut ver = Writer::new();
        ver.w_u16(1);
        let mut autoinc = Writer::new();
        autoinc.w_u32(1);
        autoinc.w_u32(0);

        let mut top = Writer::new();
        top.w_chunk(GAMEMTLS_CHUNK_VERSION, &ver.finish()).unwrap();
        top.w_chunk(GAMEMTLS_CHUNK_AUTOINC, &autoinc.finish())
            .unwrap();
        top.w_chunk(GAMEMTLS_CHUNK_MTLS, &mtls.finish()).unwrap();
        top.w_chunk(GAMEMTLS_CHUNK_MTLS_PAIR, &[]).unwrap();
        top.finish()
    }

    fn basic_material_main(id: i32, name: &str) -> Vec<u8> {
        let mut w = Writer::new();
        w.w_i32(id);
        w.w_stringz(name).unwrap();
        w.finish()
    }

    fn basic_material_physics() -> Vec<u8> {
        let mut w = Writer::new();
        for f in [1.0f32, 1.0, 1.0, 0.0, 0.1] {
            w.w_f32(XrF32(f.to_bits()));
        }
        w.finish()
    }

    fn basic_material_factors(shoot: u32) -> Vec<u8> {
        let mut w = Writer::new();
        w.w_f32(XrF32(shoot));
        for f in [1.0f32, 0.0, 0.5] {
            w.w_f32(XrF32(f.to_bits()));
        }
        w.finish()
    }

    #[test]
    fn gamemtl_cop_quirk_cp1251_desc_0x1005() {
        // Real CoP wire bytes for "Бетонная стена — тест Ёжик №1\0" in Windows-1251.
        let desc_cp1251: &[u8] = &[
            0xC1, 0xE5, 0xF2, 0xEE, 0xED, 0xED, 0xE0, 0xFF, 0x20, 0xF1, 0xF2, 0xE5, 0xED, 0xE0,
            0x20, 0x97, 0x20, 0xF2, 0xE5, 0xF1, 0xF2, 0x20, 0xA8, 0xE6, 0xE8, 0xEA, 0x20, 0xB9,
            0x31, 0x00,
        ];
        let flags = 0x0000_0004u32.to_le_bytes().to_vec();
        let raw = build_single_material_gamemtl(&[
            (GAMEMTL_CHUNK_MAIN, basic_material_main(0, "materials\\concrete")),
            (GAMEMTL_CHUNK_DESC, desc_cp1251.to_vec()),
            (GAMEMTL_CHUNK_FLAGS, flags),
            (GAMEMTL_CHUNK_PHYSICS, basic_material_physics()),
            (GAMEMTL_CHUNK_FACTORS, basic_material_factors(0.1f32.to_bits())),
        ]);

        let unpacked = unpack_gamemtl(&raw).unwrap();
        assert_eq!(
            unpacked.materials[0].desc.as_deref(),
            Some("Бетонная стена — тест Ёжик №1")
        );

        let toml_text = toml::to_string_pretty(&unpacked).unwrap();
        let reparsed: GameMtlDoc = toml::from_str(&toml_text).unwrap();
        let repacked = pack_gamemtl(&reparsed).unwrap();
        assert_eq!(repacked, raw);

        // Verify raw chunk 0x1005 bytes survived verbatim.
        let top = parse_chunks(&repacked).unwrap();
        let mtls = parse_chunks(top.iter().find(|(id, _)| *id == GAMEMTLS_CHUNK_MTLS).unwrap().1)
            .unwrap();
        let mat_sub = parse_chunks(mtls[0].1).unwrap();
        let desc_payload = mat_sub
            .iter()
            .find(|(id, _)| *id == GAMEMTL_CHUNK_DESC)
            .unwrap()
            .1;
        assert_eq!(desc_payload, desc_cp1251);
    }

    #[test]
    fn gamemtl_cop_quirk_factors_mp_before_flotation() {
        let flags = 0x2000_0004u32.to_le_bytes().to_vec();
        let factors_mp = 0.25f32.to_bits().to_le_bytes().to_vec();
        let flotation = 0.75f32.to_bits().to_le_bytes().to_vec();
        let raw = build_single_material_gamemtl(&[
            (GAMEMTL_CHUNK_MAIN, basic_material_main(1, "default")),
            (GAMEMTL_CHUNK_FLAGS, flags),
            (GAMEMTL_CHUNK_PHYSICS, basic_material_physics()),
            (GAMEMTL_CHUNK_FACTORS, basic_material_factors(0.25f32.to_bits())),
            (GAMEMTL_CHUNK_FACTORS_MP, factors_mp),
            (GAMEMTL_CHUNK_FLOTATION, flotation),
        ]);

        let unpacked = unpack_gamemtl(&raw).unwrap();
        assert!(
            unpacked.materials[0].chunk_order.is_empty(),
            "CoP order 0x1008 before 0x1004 should match DEFAULT_MTL_ORDER"
        );
        assert_eq!(
            unpacked.materials[0].shoot_factor_mp,
            Some(XrF32(0.25f32.to_bits()))
        );
        assert_eq!(
            unpacked.materials[0].flotation_factor,
            Some(XrF32(0.75f32.to_bits()))
        );

        let toml_text = toml::to_string_pretty(&unpacked).unwrap();
        let reparsed: GameMtlDoc = toml::from_str(&toml_text).unwrap();
        let repacked = pack_gamemtl(&reparsed).unwrap();
        assert_eq!(repacked, raw);

        let top = parse_chunks(&repacked).unwrap();
        let mtls = parse_chunks(top.iter().find(|(id, _)| *id == GAMEMTLS_CHUNK_MTLS).unwrap().1)
            .unwrap();
        let order: Vec<u32> = parse_chunks(mtls[0].1)
            .unwrap()
            .into_iter()
            .map(|(id, _)| id)
            .collect();
        let mp_pos = order.iter().position(|&id| id == 0x1008).unwrap();
        let fl_pos = order.iter().position(|&id| id == 0x1004).unwrap();
        assert!(mp_pos < fl_pos, "0x1008 must be emitted before 0x1004");
    }

    #[test]
    fn particles_cop_quirk_edata_0x0024_roundtrip() {
        let edata_raw: &[u8] = &[0xde, 0xad, 0xbe, 0xef, 0x00, 0xff, 0x13, 0x37, 0x42];
        let mut ver = Writer::new();
        ver.w_u16(1);
        let mut name = Writer::new();
        name.w_stringz("test\\edata_quirk").unwrap();
        let mut eff_data = Writer::new();
        eff_data.w_u32(16);
        let mut actions = Writer::new();
        actions.w_u32(0); // zero actions
        let mut flags = Writer::new();
        flags.w_u32(0x0001_0000);

        let mut ped = Writer::new();
        ped.w_chunk(PED_CHUNK_VERSION, &ver.finish()).unwrap();
        ped.w_chunk(PED_CHUNK_NAME, &name.finish()).unwrap();
        ped.w_chunk(PED_CHUNK_EFFECTDATA, &eff_data.finish())
            .unwrap();
        ped.w_chunk(PED_CHUNK_ACTIONLIST, &actions.finish())
            .unwrap();
        ped.w_chunk(PED_CHUNK_FLAGS, &flags.finish()).unwrap();
        ped.w_chunk(PED_CHUNK_EDATA, edata_raw).unwrap();

        let mut gen2 = Writer::new();
        gen2.w_chunk(0, &ped.finish()).unwrap();

        let mut ps_ver = Writer::new();
        ps_ver.w_u16(1);
        let mut top = Writer::new();
        top.w_chunk(PS_CHUNK_VERSION, &ps_ver.finish()).unwrap();
        top.w_chunk(PS_CHUNK_SECONDGEN, &gen2.finish()).unwrap();
        top.w_chunk(PS_CHUNK_THIRDGEN, &[]).unwrap();
        let raw = top.finish();

        let unpacked = unpack_particles(&raw).unwrap();
        assert_eq!(
            unpacked.effects[0].editor_data_hex.as_deref(),
            Some("deadbeef00ff133742")
        );

        let toml_text = toml::to_string_pretty(&unpacked).unwrap();
        assert!(toml_text.contains("editor_data_hex = \"deadbeef00ff133742\""));

        let reparsed: ParticlesDoc = toml::from_str(&toml_text).unwrap();
        let repacked = pack_particles(&reparsed).unwrap();
        assert_eq!(repacked, raw);
    }

    #[test]
    fn xr_cop_quirk_negative_zero_bits_roundtrip() {
        let neg_zero_bits = 0x8000_0000u32;
        let flags = 0x0000_0004u32.to_le_bytes().to_vec();
        let raw = build_single_material_gamemtl(&[
            (GAMEMTL_CHUNK_MAIN, basic_material_main(0, "neg_zero_mtl")),
            (GAMEMTL_CHUNK_FLAGS, flags),
            (GAMEMTL_CHUNK_PHYSICS, basic_material_physics()),
            (GAMEMTL_CHUNK_FACTORS, basic_material_factors(neg_zero_bits)),
        ]);

        let unpacked = unpack_gamemtl(&raw).unwrap();
        assert_eq!(unpacked.materials[0].shoot_factor, XrF32(neg_zero_bits));

        let toml_text = toml::to_string_pretty(&unpacked).unwrap();
        assert!(
            toml_text.contains("shoot_factor = \"bits:0x80000000\""),
            "expected -0.0f serialized via bits:0x80000000, got:\n{toml_text}"
        );

        let reparsed: GameMtlDoc = toml::from_str(&toml_text).unwrap();
        let repacked = pack_gamemtl(&reparsed).unwrap();
        assert_eq!(repacked, raw);

        // Explicitly confirm little-endian IEEE-754 -0.0f bytes in chunk 0x1003.
        let top = parse_chunks(&repacked).unwrap();
        let mtls = parse_chunks(top.iter().find(|(id, _)| *id == GAMEMTLS_CHUNK_MTLS).unwrap().1)
            .unwrap();
        let mat_sub = parse_chunks(mtls[0].1).unwrap();
        let factors_payload = mat_sub
            .iter()
            .find(|(id, _)| *id == GAMEMTL_CHUNK_FACTORS)
            .unwrap()
            .1;
        assert_eq!(&factors_payload[0..4], &[0x00, 0x00, 0x00, 0x80]);
    }
}
