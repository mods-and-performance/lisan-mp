//! The pad while a page has the focus: `vimp nui` reads it itself (XInput, and PlayStation pads through
//! their HID reports) and turns it into the mouse and keys of the page window:
//!
//!   left stick         moves the cursor (faster the further it is pushed)
//!   A / cross          the left mouse button
//!   B / circle         Escape
//!   d-pad              the arrow keys (held: repeated)
//!   right stick        scrolls
//!
//! The page window reads the pad, not the game: once the page window is in front, a game that reads pads
//! through SDL (larp) no longer sees a PlayStation pad's presses, and XInput never sees one at all. What
//! is here is plain logic (tested); the Windows half that reads the devices and sends the input is in
//! mod.rs.

/// XInput's button bits (XINPUT_GAMEPAD_*), the shape every source is put in.
pub const UP: u16 = 0x0001;
pub const DOWN: u16 = 0x0002;
pub const LEFT: u16 = 0x0004;
pub const RIGHT: u16 = 0x0008;
pub const START: u16 = 0x0010;
pub const BACK: u16 = 0x0020;
pub const L3: u16 = 0x0040;
pub const R3: u16 = 0x0080;
pub const LB: u16 = 0x0100;
pub const RB: u16 = 0x0200;
pub const A: u16 = 0x1000;
pub const B: u16 = 0x2000;
pub const X: u16 = 0x4000;
pub const Y: u16 = 0x8000;

/// One pad (or every pad merged), as XInput gives it: sticks -32768..32767 with up and right positive.
#[derive(Debug, Default, Clone, Copy, PartialEq, Eq)]
pub struct Pad {
    pub buttons: u16,
    pub lx: i16,
    pub ly: i16,
    pub rx: i16,
    pub ry: i16,
}

impl Pad {
    /// Buttons ORed, each stick from the pad that pushes it furthest.
    pub fn merge(&mut self, o: &Pad) {
        self.buttons |= o.buttons;
        let far = |x: i16, y: i16| (x as i32).abs() + (y as i32).abs();
        if far(o.lx, o.ly) > far(self.lx, self.ly) {
            self.lx = o.lx;
            self.ly = o.ly;
        }
        if far(o.rx, o.ry) > far(self.rx, self.ry) {
            self.rx = o.rx;
            self.ry = o.ry;
        }
    }
}

/// Sony's pads by USB product id (vendor 0x054C).
pub const SONY: u16 = 0x054C;
#[derive(Debug, Clone, Copy, PartialEq, Eq)]
pub enum Sony {
    DualSense,
    Ds4,
}
pub fn sony_kind(vendor: u16, product: u16) -> Option<Sony> {
    if vendor != SONY {
        return None;
    }
    match product {
        0x0CE6 | 0x0DF2 => Some(Sony::DualSense), // DualSense, DualSense Edge
        0x05C4 | 0x09CC | 0x0BA0 => Some(Sony::Ds4), // DS4 v1, v2, wireless adapter
        _ => None,
    }
}

/// A stick byte (0..255, 128 the middle) to XInput's range; `flip` for Y (HID: down is larger).
fn axis(v: u8, flip: bool) -> i16 {
    let c = if flip { 127 - v as i32 } else { v as i32 - 128 };
    (if c >= 0 { c * 32767 / 127 } else { c * 256 }) as i16
}

/// The hat (low nibble: 0 north, clockwise to 7, 8 none) and the face buttons (square 0x10, cross 0x20,
/// circle 0x40, triangle 0x80) of a Sony report's first button byte.
fn face_and_hat(b: u8) -> u16 {
    let mut out = match b & 0x0F {
        0 => UP,
        1 => UP | RIGHT,
        2 => RIGHT,
        3 => DOWN | RIGHT,
        4 => DOWN,
        5 => DOWN | LEFT,
        6 => LEFT,
        7 => UP | LEFT,
        _ => 0,
    };
    if b & 0x10 != 0 {
        out |= X;
    }
    if b & 0x20 != 0 {
        out |= A;
    }
    if b & 0x40 != 0 {
        out |= B;
    }
    if b & 0x80 != 0 {
        out |= Y;
    }
    out
}

/// The second button byte: L1 0x01, R1 0x02, (L2 0x04, R2 0x08), share/create 0x10, options 0x20, L3 0x40, R3 0x80.
fn shoulders(b: u8) -> u16 {
    let mut out = 0;
    for (bit, x) in [(0x01, LB), (0x02, RB), (0x10, BACK), (0x20, START), (0x40, L3), (0x80, R3)] {
        if b & bit != 0 {
            out |= x;
        }
    }
    out
}

/// One input report of a DualSense or DualShock 4, USB or Bluetooth (with its report id first, as ReadFile
/// gives it). None for a report of another kind.
pub fn parse_sony(kind: Sony, r: &[u8]) -> Option<Pad> {
    // Where the sticks start and where the first button byte is.
    let (sticks, buttons) = match (kind, r.first()?) {
        // DualSense over USB, and over Bluetooth once the full report is on (what games ask for).
        (Sony::DualSense, 0x01) if r.len() > 10 => (1, 8),
        (Sony::DualSense, 0x31) => (2, 9),
        // A DualSense over Bluetooth before anyone asked for the full report: DS4's short layout.
        (Sony::DualSense, 0x01) => (1, 5),
        (Sony::Ds4, 0x01) => (1, 5),
        (Sony::Ds4, 0x11) => (3, 7),
        _ => return None,
    };
    if r.len() < buttons + 2 || r.len() < sticks + 4 {
        return None;
    }
    Some(Pad {
        buttons: face_and_hat(r[buttons]) | shoulders(r[buttons + 1]),
        lx: axis(r[sticks], false),
        ly: axis(r[sticks + 1], true),
        rx: axis(r[sticks + 2], false),
        ry: axis(r[sticks + 3], true),
    })
}

/// What the page window does for the pad.
#[derive(Debug, Clone, PartialEq)]
pub enum Act {
    /// Move the cursor by this many pixels.
    Move(f64, f64),
    /// The left mouse button.
    Button(bool),
    /// A key (a Windows virtual-key code) down or up.
    Key(u16, bool),
    /// Scroll by this many wheel units (120 a notch; positive: away from the player, up the page).
    Wheel(i32),
}

pub const VK_ESCAPE: u16 = 0x1B;
pub const VK_LEFT: u16 = 0x25;
pub const VK_UP: u16 = 0x26;
pub const VK_RIGHT: u16 = 0x27;
pub const VK_DOWN: u16 = 0x28;

/// The stick's dead middle and the cursor's top speed (pixels a second at 1080 pixels high).
pub const DEADZONE: f64 = 0.24;
pub const TOP_SPEED: f64 = 1500.0;
/// A held d-pad: the first repeat after this long, then one every REPEAT_EVERY (seconds).
pub const REPEAT_AFTER: f64 = 0.4;
pub const REPEAT_EVERY: f64 = 0.08;
/// Wheel units a second with the right stick all the way.
pub const WHEEL_SPEED: f64 = 1800.0;

/// A stick's push past the dead middle, 0..1 on each axis, with a curve: small pushes are slow and fine.
pub fn stick(x: i16, y: i16) -> (f64, f64) {
    let (fx, fy) = (x as f64 / 32767.0, y as f64 / 32767.0);
    let mag = (fx * fx + fy * fy).sqrt();
    if mag <= DEADZONE {
        return (0.0, 0.0);
    }
    let m = ((mag.min(1.0) - DEADZONE) / (1.0 - DEADZONE)).powi(2);
    (fx / mag * m, fy / mag * m)
}

/// The pad's state from one look to the next, and what changed into Acts.
#[derive(Debug, Default)]
pub struct Mapper {
    last: u16,
    held_for: f64,  // the d-pad direction held, seconds
    repeats: u32,
    sub: (f64, f64), // the fraction of a pixel not yet moved
    wheel: f64,
}

const DPAD: [(u16, u16); 4] = [(UP, VK_UP), (DOWN, VK_DOWN), (LEFT, VK_LEFT), (RIGHT, VK_RIGHT)];

impl Mapper {
    /// The pad now, `dt` seconds after the last look, on a window `height` pixels high.
    pub fn step(&mut self, p: &Pad, dt: f64, height: f64) -> Vec<Act> {
        let mut out = Vec::new();
        let dt = dt.clamp(0.0, 0.1); // a stall is not a jump across the screen
        let (sx, sy) = stick(p.lx, p.ly);
        if sx != 0.0 || sy != 0.0 {
            let speed = TOP_SPEED * (height.max(240.0) / 1080.0);
            self.sub.0 += sx * speed * dt;
            self.sub.1 -= sy * speed * dt; // the screen's y goes down
            let (mx, my) = (self.sub.0.trunc(), self.sub.1.trunc());
            if mx != 0.0 || my != 0.0 {
                out.push(Act::Move(mx, my));
                self.sub.0 -= mx;
                self.sub.1 -= my;
            }
        } else {
            self.sub = (0.0, 0.0);
        }

        let (now, was) = (p.buttons, self.last);
        let edge = |bit: u16| (now & bit != 0, was & bit != 0);
        let (n, w) = edge(A);
        if n != w {
            out.push(Act::Button(n));
        }
        let (n, w) = edge(B);
        if n != w {
            out.push(Act::Key(VK_ESCAPE, n));
        }
        for (bit, vk) in DPAD {
            let (n, w) = edge(bit);
            if n && !w {
                out.push(Act::Key(vk, true));
            } else if !n && w {
                out.push(Act::Key(vk, false));
            }
        }
        // Held d-pad: repeats of the key held (as a keyboard does: downs without ups).
        let dpad = now & (UP | DOWN | LEFT | RIGHT);
        if dpad != 0 && dpad == was & (UP | DOWN | LEFT | RIGHT) {
            self.held_for += dt;
            let due = if self.held_for < REPEAT_AFTER { 0 } else { 1 + ((self.held_for - REPEAT_AFTER) / REPEAT_EVERY) as u32 };
            while self.repeats < due {
                self.repeats += 1;
                for (bit, vk) in DPAD {
                    if dpad & bit != 0 {
                        out.push(Act::Key(vk, true));
                    }
                }
            }
        } else {
            self.held_for = 0.0;
            self.repeats = 0;
        }

        let (_, wy) = stick(p.rx, p.ry);
        if wy != 0.0 {
            self.wheel += wy * WHEEL_SPEED * dt;
            let w = self.wheel.trunc();
            if w != 0.0 {
                out.push(Act::Wheel(w as i32));
                self.wheel -= w;
            }
        } else {
            self.wheel = 0.0;
        }
        self.last = now;
        out
    }

    /// Lets go of whatever is held (the focus ended, or the pad went away): button and keys up.
    pub fn release(&mut self) -> Vec<Act> {
        let mut out = Vec::new();
        if self.last & A != 0 {
            out.push(Act::Button(false));
        }
        if self.last & B != 0 {
            out.push(Act::Key(VK_ESCAPE, false));
        }
        for (bit, vk) in DPAD {
            if self.last & bit != 0 {
                out.push(Act::Key(vk, false));
            }
        }
        *self = Mapper::default();
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn pad(buttons: u16, lx: i16, ly: i16) -> Pad {
        Pad { buttons, lx, ly, ..Default::default() }
    }

    #[test]
    fn a_resting_stick_does_not_move_the_cursor() {
        let mut m = Mapper::default();
        assert!(m.step(&pad(0, 3000, -4000), 0.016, 1080.0).is_empty());
        assert_eq!(stick(7000, 0), (0.0, 0.0));
    }

    #[test]
    fn the_stick_moves_the_cursor_right_and_up() {
        let mut m = Mapper::default();
        // All the way right for a tenth of a second: the top speed's tenth.
        let a = m.step(&pad(0, 32767, 0), 0.1, 1080.0);
        assert_eq!(a, vec![Act::Move(150.0, 0.0)]);
        // Up on the stick is up the screen (y smaller).
        let a = m.step(&pad(0, 0, 32767), 0.1, 1080.0);
        assert_eq!(a, vec![Act::Move(0.0, -150.0)]);
        // Faster on a taller window.
        let a = m.step(&pad(0, 32767, 0), 0.1, 2160.0);
        assert_eq!(a, vec![Act::Move(300.0, 0.0)]);
    }

    #[test]
    fn small_pushes_are_slow_and_add_up() {
        let mut m = Mapper::default();
        let mut x = 0.0;
        for _ in 0..60 {
            for a in m.step(&pad(0, 13000, 0), 1.0 / 60.0, 1080.0) {
                if let Act::Move(dx, _) = a {
                    x += dx;
                }
            }
        }
        // About 0.4 of the way: ((0.397-0.24)/0.76)^2 of the top speed, a second of it.
        assert!(x > 50.0 && x < 80.0, "{x}");
    }

    #[test]
    fn a_stall_is_not_a_jump() {
        let mut m = Mapper::default();
        assert_eq!(m.step(&pad(0, 32767, 0), 2.0, 1080.0), vec![Act::Move(150.0, 0.0)]);
    }

    #[test]
    fn cross_clicks_and_circle_is_escape() {
        let mut m = Mapper::default();
        assert_eq!(m.step(&pad(A, 0, 0), 0.016, 1080.0), vec![Act::Button(true)]);
        assert!(m.step(&pad(A, 0, 0), 0.016, 1080.0).is_empty());
        assert_eq!(m.step(&pad(B, 0, 0), 0.016, 1080.0), vec![Act::Button(false), Act::Key(VK_ESCAPE, true)]);
        assert_eq!(m.step(&pad(0, 0, 0), 0.016, 1080.0), vec![Act::Key(VK_ESCAPE, false)]);
    }

    #[test]
    fn the_dpad_is_the_arrows_and_repeats_when_held() {
        let mut m = Mapper::default();
        assert_eq!(m.step(&pad(DOWN, 0, 0), 0.016, 1080.0), vec![Act::Key(VK_DOWN, true)]);
        let mut downs = 0;
        for _ in 0..60 {
            downs += m.step(&pad(DOWN, 0, 0), 1.0 / 60.0, 1080.0).iter().filter(|a| **a == Act::Key(VK_DOWN, true)).count();
        }
        // One second held: the first repeat at 0.4 s, then every 0.08 s: 1 + 7.
        assert_eq!(downs, 8);
        assert_eq!(m.step(&pad(0, 0, 0), 0.016, 1080.0), vec![Act::Key(VK_DOWN, false)]);
    }

    #[test]
    fn the_right_stick_scrolls() {
        let mut m = Mapper::default();
        let a = m.step(&Pad { ry: 32767, ..Default::default() }, 0.1, 1080.0);
        assert_eq!(a, vec![Act::Wheel(180)]);
        let a = m.step(&Pad { ry: -32767, ..Default::default() }, 0.1, 1080.0);
        assert_eq!(a, vec![Act::Wheel(-180)]);
    }

    #[test]
    fn release_lets_go_of_everything_held() {
        let mut m = Mapper::default();
        m.step(&pad(A | B | LEFT, 0, 0), 0.016, 1080.0);
        assert_eq!(m.release(), vec![Act::Button(false), Act::Key(VK_ESCAPE, false), Act::Key(VK_LEFT, false)]);
        assert!(m.release().is_empty());
    }

    #[test]
    fn pads_merge() {
        let mut p = pad(A, 100, 0);
        p.merge(&pad(LEFT, -20000, 5));
        assert_eq!(p, pad(A | LEFT, -20000, 5));
    }

    #[test]
    fn sony_reports() {
        assert_eq!(sony_kind(0x054C, 0x0CE6), Some(Sony::DualSense));
        assert_eq!(sony_kind(0x054C, 0x09CC), Some(Sony::Ds4));
        assert_eq!(sony_kind(0x045E, 0x0CE6), None);

        // DualSense over USB: 64 bytes, sticks at 1..4, buttons at 8 and 9. Cross held, hat east, L1.
        let mut r = vec![0u8; 64];
        r[0] = 0x01;
        r[1..5].copy_from_slice(&[255, 0, 128, 128]);
        r[8] = 0x20 | 2;
        r[9] = 0x01;
        let p = parse_sony(Sony::DualSense, &r).unwrap();
        assert_eq!(p.buttons, A | RIGHT | LB);
        assert_eq!((p.lx, p.ly), (32767, 32767)); // right, and up (0 is up on HID)
        assert_eq!((p.rx, p.ry), (0, -256)); // the middle: well inside the dead zone

        // DualSense over Bluetooth, full report: one byte later. Circle, hat 8 (none).
        let mut r = vec![0u8; 78];
        r[0] = 0x31;
        r[2..6].copy_from_slice(&[0, 255, 128, 128]);
        r[9] = 0x40 | 8;
        let p = parse_sony(Sony::DualSense, &r).unwrap();
        assert_eq!(p.buttons, B);
        assert_eq!((p.lx, p.ly), (-32768, -32768));

        // DualSense over Bluetooth, short report (10 bytes): DS4's layout. Triangle, hat north-west.
        let mut r = vec![0u8; 10];
        r[0] = 0x01;
        r[1..5].copy_from_slice(&[128; 4]);
        r[5] = 0x80 | 7;
        let p = parse_sony(Sony::DualSense, &r).unwrap();
        assert_eq!(p.buttons, Y | UP | LEFT);

        // DS4 over USB and over Bluetooth (0x11: two bytes later).
        let mut r = vec![0u8; 64];
        r[0] = 0x01;
        r[1..5].copy_from_slice(&[128; 4]);
        r[5] = 0x10 | 4;
        r[6] = 0x20;
        assert_eq!(parse_sony(Sony::Ds4, &r).unwrap().buttons, X | DOWN | START);
        let mut r = vec![0u8; 78];
        r[0] = 0x11;
        r[3..7].copy_from_slice(&[128; 4]);
        r[7] = 0x20 | 8;
        assert_eq!(parse_sony(Sony::Ds4, &r).unwrap().buttons, A);

        // Other reports, and short ones.
        assert_eq!(parse_sony(Sony::DualSense, &[0x05, 1, 2]), None);
        assert_eq!(parse_sony(Sony::Ds4, &[0x01, 128]), None);
        assert_eq!(parse_sony(Sony::Ds4, &[]), None);
    }
}
