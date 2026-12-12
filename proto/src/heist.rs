//! Robberies and the police between players (docs/HEIST.md): what the client asks and what the server shows it,
//! as blobs of `blob::KIND_HEIST`. The server decides everything (server/src/heist.rs); the client shows its view.
//!
//! Client to server: u8 action, then for ROB and INSIDE a u8 (1: the game says we are inside a building).
//! Server to client: u8 sort (MSG_VIEW or MSG_NOTE), then the body. A client that never sent ACT_HELLO gets none.

use crate::blob::{put_str, take_str};

/// "I show robberies": from then on the server sends this client its view.
pub const ACT_HELLO: u8 = 0;
/// Rob the place we are in.
pub const ACT_ROB: u8 = 1;
/// Join the robbery going on.
pub const ACT_HELP: u8 = 2;
/// Go on duty as police.
pub const ACT_COP: u8 = 3;
/// Off duty, or out of the robbery.
pub const ACT_QUIT: u8 = 4;
/// We went into a building (u8 1) or out of one (0): where robbing is possible.
pub const ACT_INSIDE: u8 = 5;

pub const MSG_VIEW: u8 = 0;
pub const MSG_NOTE: u8 = 1;

pub const ROLE_CIV: u8 = 0;
pub const ROLE_ROBBER: u8 = 1;
pub const ROLE_COP: u8 = 2;

/// Nothing going on (for us).
pub const PHASE_NONE: u8 = 0;
/// A robbery going on: we are in it, are asked about it, or are police on the way to it.
pub const PHASE_ROBBING: u8 = 1;
/// The robbers run: we are one of them, or police after them.
pub const PHASE_GETAWAY: u8 = 2;

/// We could rob the place we are in.
pub const VF_CAN_ROB: u8 = 1;
/// A robbery is going on and we may help or respond.
pub const VF_OFFER: u8 = 2;
/// We were just arrested: hands up.
pub const VF_CUFFED: u8 = 4;
/// `at` holds a place to show.
pub const VF_PLACE: u8 = 8;
/// A police officer is near (robbers), or an arrest is going on (police).
pub const VF_HEAT: u8 = 16;

/// Notice colours.
pub const TONE_INFO: u8 = 0;
pub const TONE_GOOD: u8 = 1;
pub const TONE_BAD: u8 = 2;
pub const TONE_POLICE: u8 = 3;

/// What one player sees of it all.
#[derive(Debug, Clone, PartialEq, Default)]
pub struct View {
    pub role: u8,
    pub phase: u8,
    pub flags: u8,
    /// 0..100: the till (robbing), getting away (robbers running), the arrest (police).
    pub progress: u8,
    pub crew: u8,
    pub cops: u8,
    /// The player's money.
    pub cash: u32,
    /// What the robbery has taken so far; once running, our own share of it.
    pub take: u32,
    /// The place to go: the store, or where the police last saw the suspect.
    pub at: [f32; 3],
    /// The suspect's network id (police), 0 for none.
    pub suspect: u16,
    /// The police car's model key, 0 while the server knows none.
    pub police_model: u64,
    /// The store, or the suspect's name.
    pub title: String,
}

/// The fixed part of a view, before its title.
const VIEW_HEAD: usize = 37;

pub fn view(v: &View) -> Vec<u8> {
    let mut b = vec![MSG_VIEW, v.role, v.phase, v.flags, v.progress, v.crew, v.cops];
    b.extend_from_slice(&v.cash.to_le_bytes());
    b.extend_from_slice(&v.take.to_le_bytes());
    for f in v.at {
        b.extend_from_slice(&f.to_le_bytes());
    }
    b.extend_from_slice(&v.suspect.to_le_bytes());
    b.extend_from_slice(&v.police_model.to_le_bytes());
    put_str(&mut b, &v.title);
    b
}

pub fn read_view(b: &[u8]) -> Option<View> {
    if b.len() < VIEW_HEAD || b[0] != MSG_VIEW {
        return None;
    }
    let u32_at = |i: usize| u32::from_le_bytes(b[i..i + 4].try_into().unwrap());
    let f32_at = |i: usize| f32::from_le_bytes(b[i..i + 4].try_into().unwrap());
    let mut rest = &b[VIEW_HEAD..];
    Some(View {
        role: b[1],
        phase: b[2],
        flags: b[3],
        progress: b[4],
        crew: b[5],
        cops: b[6],
        cash: u32_at(7),
        take: u32_at(11),
        at: [f32_at(15), f32_at(19), f32_at(23)],
        suspect: u16::from_le_bytes([b[27], b[28]]),
        police_model: u64::from_le_bytes(b[29..37].try_into().unwrap()),
        title: take_str(&mut rest)?.to_string(),
    })
}

/// A notice: its colour, what stands out (a name), the rest.
pub fn note(tone: u8, strong: &str, rest: &str) -> Vec<u8> {
    let mut b = vec![MSG_NOTE, tone];
    put_str(&mut b, strong);
    put_str(&mut b, rest);
    b
}

pub fn read_note(b: &[u8]) -> Option<(u8, String, String)> {
    if b.len() < 2 || b[0] != MSG_NOTE {
        return None;
    }
    let mut rest = &b[2..];
    Some((b[1], take_str(&mut rest)?.to_string(), take_str(&mut rest)?.to_string()))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn views_and_notes_round_trip() {
        let v = View {
            role: ROLE_COP,
            phase: PHASE_GETAWAY,
            flags: VF_PLACE | VF_HEAT,
            progress: 42,
            crew: 2,
            cops: 1,
            cash: 123_456,
            take: 2_500,
            at: [-1192.5, 102.25, 0.5],
            suspect: 7,
            police_model: 0xAB8A_9425_D879_B1C4,
            title: "Gas station".into(),
        };
        let b = view(&v);
        assert_eq!(read_view(&b), Some(v));
        for n in 0..b.len() {
            assert_eq!(read_view(&b[..n]), None, "cut at {n}");
        }
        let n = note(TONE_BAD, "Rosa", "was arrested");
        assert_eq!(read_note(&n), Some((TONE_BAD, "Rosa".into(), "was arrested".into())));
        assert_eq!(read_note(&b), None);
    }
}
