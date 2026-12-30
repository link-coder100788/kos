//! TrueType and OpenType fonts for the desktop, from `/.kos/fonts`.
//!
//! Two faces: `Ui`, the font window titles, menus, buttons and the Browser
//! use (`font.ui`), and `Mono`, the Terminal's (`font.mono`, at
//! `font.terminal_size` pixels). Each setting names a font file in
//! `/.kos/fonts` without its extension (`DejaVuSans` for
//! `DejaVuSans.ttf`), or `classic`, the built-in 8x8 bitmap font. Any
//! `.ttf` or `.otf` copied into the folder can be picked.
//!
//! fontdue (`no_std`) turns each glyph's outline into coverage (0-255 per
//! pixel) once per size; glyphs are kept in a cache, and drawing blends
//! the coverage over what's there, so text is anti-aliased.
//!
//! Only the UI task draws, but the lock keeps `text_width` safe anywhere.

use alloc::string::{String, ToString};
use alloc::vec::Vec;
use fontdue::{Font, FontSettings};
use hashbrown::HashMap;
use crate::filesys::fs_ipc::{fs_call_as, FsRequest, FsResponse};
use crate::std::lock::mutex::Mutex;
use crate::ui::gfx::Surface;
use crate::users::ROOT;

pub const FONTS_DIR: &str = "/.kos/fonts";
/// The built-in bitmap font's name in the settings.
pub const CLASSIC: &str = "classic";

#[derive(Clone, Copy, PartialEq, Eq, Hash)]
pub enum Face {
    Ui = 0,
    Mono = 1,
}

/// One rasterized glyph: coverage rows, and where it sits from the pen.
struct Glyph {
    /// Left edge from the pen position.
    left: i32,
    /// Top edge above the baseline.
    top: i32,
    w: i32,
    h: i32,
    advance: f32,
    coverage: Vec<u8>,
}

struct Loaded {
    name: String,
    font: Font,
}

struct Fonts {
    faces: [Option<Loaded>; 2],
    /// (face, character, pixel size) -> its glyph.
    cache: HashMap<(Face, char, u16), Glyph>,
}

/// Glyphs kept before the cache starts over.
const CACHE_MAX: usize = 4096;

static FONTS: Mutex<Option<Fonts>> = Mutex::new(None);

/// The font files in `/.kos/fonts`, as names the settings take (sorted),
/// with `classic` first.
pub fn available() -> Vec<String> {
    let mut names = Vec::new();
    if let FsResponse::Listing(entries) = fs_call_as(ROOT, FsRequest::List { cwd: "/".into(), path: FONTS_DIR.into() }) {
        for e in entries.iter().filter(|e| !e.is_dir) {
            let lower = e.name.to_ascii_lowercase();
            if lower.ends_with(".ttf") || lower.ends_with(".otf") {
                names.push(e.name[..e.name.len() - 4].to_string());
            }
        }
    }
    names.sort_by_key(|n| n.to_ascii_lowercase());
    names.insert(0, String::from(CLASSIC));
    names
}

/// Reads and parses `/.kos/fonts/<name>.ttf` (or `.otf`).
fn load(name: &str) -> Result<Font, String> {
    for ext in [".ttf", ".otf"] {
        let path = alloc::format!("{}/{}{}", FONTS_DIR, name, ext);
        if let FsResponse::Data(bytes) = fs_call_as(ROOT, FsRequest::Read { cwd: "/".into(), path: path.clone() }) {
            let started = crate::arch::timer::uptime_ms();
            let font = Font::from_bytes(bytes, FontSettings::default()).map_err(|e| alloc::format!("{}: {}", path, e))?;
            log::info!("font {} loaded in {} ms ({} glyphs)", path, crate::arch::timer::uptime_ms() - started, font.glyph_count());
            return Ok(font);
        }
    }
    Err(alloc::format!("no font {} in {}", name, FONTS_DIR))
}

/// Loads the fonts the settings name, if they changed. Returns whether
/// anything did (so windows need drawing again).
pub fn apply_settings() -> bool {
    let wanted = [crate::settings::get("font.ui"), crate::settings::get("font.mono")];
    let mut changed = false;
    for (i, name) in wanted.iter().enumerate() {
        let current = FONTS.lock().as_ref().and_then(|f| f.faces[i].as_ref().map(|l| l.name.clone()));
        let want = (!name.eq_ignore_ascii_case(CLASSIC)).then(|| name.clone());
        if current.as_deref().map(str::to_ascii_lowercase) == want.as_deref().map(str::to_ascii_lowercase) {
            continue;
        }
        // Parse outside the lock: it takes a while for a big font.
        let loaded = match want {
            Some(name) => match load(&name) {
                Ok(font) => Some(Loaded { name, font }),
                Err(e) => {
                    log::warn!("{}; using the classic font", e);
                    None
                }
            },
            None => None,
        };
        let mut fonts = FONTS.lock();
        let fonts = fonts.get_or_insert_with(|| Fonts { faces: [None, None], cache: HashMap::new() });
        // Nothing changes if it failed again (the same missing font).
        if loaded.is_none() && fonts.faces[i].is_none() {
            continue;
        }
        fonts.faces[i] = loaded;
        fonts.cache.retain(|k, _| k.0 as usize != i);
        changed = true;
    }
    changed
}

/// Whether `face` has a TrueType font (else text uses the classic one).
pub fn active(face: Face) -> bool {
    FONTS.lock().as_ref().is_some_and(|f| f.faces[face as usize].is_some())
}

fn glyph<'a>(fonts: &'a mut Fonts, face: Face, c: char, px: u16) -> Option<&'a Glyph> {
    let font = &fonts.faces[face as usize].as_ref()?.font;
    if fonts.cache.len() >= CACHE_MAX {
        fonts.cache.clear();
    }
    Some(fonts.cache.entry((face, c, px)).or_insert_with(|| {
        let (m, coverage) = font.rasterize(c, px as f32);
        Glyph {
            left: m.xmin,
            top: m.ymin + m.height as i32,
            w: m.width as i32,
            h: m.height as i32,
            advance: m.advance_width,
            coverage,
        }
    }))
}

/// The face's ascent and descent (positive, below the baseline) at `px`.
pub fn line_metrics(face: Face, px: u16) -> Option<(i32, i32)> {
    let fonts = FONTS.lock();
    let font = &fonts.as_ref()?.faces[face as usize].as_ref()?.font;
    let m = font.horizontal_line_metrics(px as f32)?;
    Some((libm::roundf(m.ascent) as i32, libm::roundf(-m.descent) as i32))
}

/// Width of `text` in pixels at `px`, as `draw` would draw it.
pub fn text_width(face: Face, text: &str, px: u16) -> Option<i32> {
    let mut fonts = FONTS.lock();
    let fonts = fonts.as_mut()?;
    fonts.faces[face as usize].as_ref()?;
    let mut pen = 0.0f32;
    for c in text.chars() {
        pen += glyph(fonts, face, c, px).map_or(0.0, |g| g.advance);
    }
    Some(libm::ceilf(pen) as i32)
}

/// The width one character takes in the mono face (its cell), at `px`.
pub fn advance(face: Face, px: u16) -> Option<i32> {
    let mut fonts = FONTS.lock();
    let fonts = fonts.as_mut()?;
    glyph(fonts, face, 'M', px).map(|g| libm::roundf(g.advance) as i32)
}

/// Blends `color` over `s` at (x, y) by `alpha` (0-255).
#[inline]
fn blend(s: &mut Surface, i: usize, color: u32, alpha: u32) {
    if alpha >= 250 {
        s.pixels[i] = color;
        return;
    }
    let dst = s.pixels[i];
    let mix = |shift: u32| {
        let a = (color >> shift) & 0xff;
        let b = (dst >> shift) & 0xff;
        ((a * alpha + b * (255 - alpha) + 127) / 255) << shift
    };
    s.pixels[i] = mix(16) | mix(8) | mix(0);
}

fn draw_glyph(s: &mut Surface, g: &Glyph, pen_x: i32, baseline: i32, color: u32) {
    let (x0, y0) = (pen_x + g.left, baseline - g.top);
    let clip = s.clip;
    for row in 0..g.h {
        let y = y0 + row;
        if y < clip.y || y >= clip.bottom() {
            continue;
        }
        for col in 0..g.w {
            let x = x0 + col;
            if x < clip.x || x >= clip.right() {
                continue;
            }
            let a = g.coverage[(row * g.w + col) as usize] as u32;
            if a != 0 {
                blend(s, (y * s.width + x) as usize, color, a);
            }
        }
    }
}

/// Draws `text` with its baseline at `baseline`, starting at `x`. Returns
/// its width, or None if the face has no font (draw it the classic way).
pub fn draw(s: &mut Surface, face: Face, x: i32, baseline: i32, text: &str, color: u32, px: u16) -> Option<i32> {
    let mut fonts = FONTS.lock();
    let fonts = fonts.as_mut()?;
    fonts.faces[face as usize].as_ref()?;
    let mut pen = x as f32;
    for c in text.chars() {
        let Some(g) = glyph(fonts, face, c, px) else { break };
        if c != ' ' {
            draw_glyph(s, g, libm::roundf(pen) as i32, baseline, color);
        }
        pen += g.advance;
    }
    Some(libm::ceilf(pen) as i32 - x)
}

/// Draws one character in a mono cell at (x, y), `cell_w` wide: centred,
/// so a font a little wider or narrower than the cell still lines up.
pub fn draw_cell(s: &mut Surface, face: Face, x: i32, baseline: i32, cell_w: i32, c: char, color: u32, px: u16) -> bool {
    let mut fonts = FONTS.lock();
    let Some(fonts) = fonts.as_mut() else { return false };
    let Some(g) = glyph(fonts, face, c, px) else { return false };
    let offset = libm::roundf((cell_w as f32 - g.advance) / 2.0) as i32;
    draw_glyph(s, g, x + offset, baseline, color);
    true
}
