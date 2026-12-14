//! Robberies and the police between players (docs/HEIST.md): what the client asks and what the server shows it,
//! as blobs of `blob::KIND_HEIST`. The server decides everything (server/src/heist.rs); the client shows its view.
//!
//! Client to server: u8 action, then what that action says below.
//! Server to client: u8 sort (MSG_VIEW, MSG_NOTE, MSG_GONE or MSG_HELD), then the body. A client that never sent ACT_HELLO gets none.

use crate::blob::{put_str, take_str};

/// "I show robberies": from then on the server sends this client its view.
pub const ACT_HELLO: u8 = 0;
/// Rob the place we are in.
// 1 was "rob the place we are in".
/// Join the robbery going on.
pub const ACT_HELP: u8 = 2;
/// Go on duty as police.
pub const ACT_COP: u8 = 3;
/// Off duty, or out of the robbery.
pub const ACT_QUIT: u8 = 4;
/// We went into a building (u8 1) or out of one (0): where robbing is possible.
pub const ACT_INSIDE: u8 = 5;
/// We hold a gun on someone of the game's own people in a building: that is how a robbery starts, or one joins it.
pub const ACT_THREATEN: u8 = 6;
/// We took something in a building: u32 dollars our game gave us for it, then `spots` (what is gone there now).
pub const ACT_TAKE: u8 = 7;
/// Our game's wanted level: u8 stars, then u8 how many of them our own deeds brought (the rest came with MSG_WANTED).
/// Without the second byte (an older client): all of them.
pub const ACT_WANTED: u8 = 8;
/// A police car of the game's own, seen: u64 model key. Kept if the server knows none yet.
pub const ACT_POLICE_CAR: u8 = 9;
/// Someone of the game's own people we hold at gunpoint: `Held`. Said again every 2 s while it lasts.
pub const ACT_HOLD: u8 = 10;
/// We did something to one of the crowd's people, another player's (docs/CROWD.md): u16 their entity, u8 HURT_*, u16 damage.
pub const ACT_HURT: u8 = 11;
/// We take one of the crowd's cars: u16 its entity, u8 CAR_*.
pub const ACT_CAR: u8 = 12;
/// How busy the shared streets are to be: u8 CROWD_*, u8 percent, u8 1 to say so in the chat.
pub const ACT_CROWD: u8 = 13;
/// Our game can run the streets around us when the server says so: u8 1 if it goes before the others (`crowd=host`).
pub const ACT_STREETS: u8 = 14;
/// Our marker on the map: u8 1 and where (3 f32), or u8 0 and zeros: none.
pub const ACT_MARK: u8 = 15;
/// Getting in (its own game holds it still); in the driver's seat (its own game gives it up).
pub const CAR_REACH: u8 = 0;
pub const CAR_TAKEN: u8 = 1;
pub const CROWD_CARS: u8 = 0;
pub const CROWD_PEOPLE: u8 = 1;
/// A gun pointed at them, a blow, a shot.
pub const HURT_AIM: u8 = 0;
pub const HURT_BLOW: u8 = 1;
pub const HURT_SHOT: u8 = 2;

pub const MSG_VIEW: u8 = 0;
pub const MSG_NOTE: u8 = 1;
/// What someone took: `spots`, to be gone in everyone's game.
pub const MSG_GONE: u8 = 2;
/// Who another player holds at gunpoint: their id (u16), then `Held`. The one like it gives up in our game too.
pub const MSG_HELD: u8 = 3;
/// What another player did to one of our people: their id (u16), then as in ACT_HURT.
pub const MSG_HURT: u8 = 4;
/// Another player takes one of our cars: their id (u16), then as in ACT_CAR.
pub const MSG_CAR: u8 = 5;
/// How busy the streets are to be, for whoever shares theirs: u8 CROWD_*, u8 percent.
pub const MSG_CROWD: u8 = 6;
/// Whether the people and traffic around us are to be our own game's: u8 1, or 0 in another player's streets. Said to
/// who sent ACT_STREETS, when it changes.
pub const MSG_STREETS: u8 = 7;
/// Another player's marker on the map: their id (u16), then as in ACT_MARK. Said to who shows chat, and to who comes later.
pub const MSG_MARK: u8 = 8;
/// Someone of the crew near us is wanted: u8 stars our game is to have at least. Said once for each rise of theirs.
pub const MSG_WANTED: u8 = 9;
/// Where the others of our crew (the kept one, `/crew`) are, in our bucket: u8 count, then per mate u16 id and 3 f32.
/// Said about once a second while it changes; an empty list takes them all off the map.
pub const MSG_CREW: u8 = 10;

pub const HELD_FREE: u8 = 0;
pub const HELD_HELD: u8 = 1;
pub const HELD_DEAD: u8 = 2;
/// No gun on them any more, and they stay scared; they run; they fight back.
pub const HELD_COWERS: u8 = 3;
pub const HELD_FLEES: u8 = 4;
pub const HELD_FIGHTS: u8 = 5;

pub const ROLE_CIV: u8 = 0;
pub const ROLE_ROBBER: u8 = 1;
pub const ROLE_COP: u8 = 2;

/// Nothing going on (for us).
pub const PHASE_NONE: u8 = 0;
/// A robbery going on: we are in it, are asked about it, or are police on the way to it.
pub const PHASE_ROBBING: u8 = 1;
/// The robbers run: we are one of them, or police after them.
pub const PHASE_GETAWAY: u8 = 2;
/// A staged heist of our crew is getting ready (a prep stage): `title` says what to do, `at` (VF_PLACE) where.
pub const PHASE_PREP: u8 = 3;

/// We lost the police: our cash is safe, and shared out once the rest of the crew are clear too (`title`: who is not).
pub const VF_SAFE: u8 = 1;
/// A robbery is going on and we may help or respond.
pub const VF_OFFER: u8 = 2;
/// We were just arrested: hands up.
pub const VF_CUFFED: u8 = 4;
/// `at` holds a place to show.
pub const VF_PLACE: u8 = 8;
/// A police officer is near (robbers), or an arrest is going on (police).
pub const VF_HEAT: u8 = 16;
/// The place (VF_PLACE) is a staged heist's drop-off: get there with no police near, and stay.
pub const VF_DROP: u8 = 32;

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
    /// 0..100: getting away (robbers running), the arrest (police).
    pub progress: u8,
    pub crew: u8,
    pub cops: u8,
    /// The player's money.
    pub cash: u32,
    /// What the whole crew has taken, less what was lost.
    pub take: u32,
    /// What we carry of it ourselves (robbers), or our suspect does (police).
    pub carry: u32,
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
const VIEW_HEAD: usize = 41;

pub fn view(v: &View) -> Vec<u8> {
    let mut b = vec![MSG_VIEW, v.role, v.phase, v.flags, v.progress, v.crew, v.cops];
    b.extend_from_slice(&v.cash.to_le_bytes());
    b.extend_from_slice(&v.take.to_le_bytes());
    for f in v.at {
        b.extend_from_slice(&f.to_le_bytes());
    }
    b.extend_from_slice(&v.suspect.to_le_bytes());
    b.extend_from_slice(&v.police_model.to_le_bytes());
    b.extend_from_slice(&v.carry.to_le_bytes());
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
        carry: u32_at(37),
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

/// A thing of the game's own world that is gone: its model key and where it was.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Spot {
    pub model: u64,
    pub at: [f32; 3],
}

/// At most this many spots in one message.
pub const MAX_SPOTS: usize = 32;

fn put_spots(b: &mut Vec<u8>, spots: &[Spot]) {
    let spots = &spots[..spots.len().min(MAX_SPOTS)];
    b.push(spots.len() as u8);
    for s in spots {
        b.extend_from_slice(&s.model.to_le_bytes());
        for f in s.at {
            b.extend_from_slice(&f.to_le_bytes());
        }
    }
}

fn take_spots(b: &[u8]) -> Option<Vec<Spot>> {
    let n = *b.first()? as usize;
    if n > MAX_SPOTS || b.len() != 1 + n * 20 {
        return None;
    }
    let one = |c: &[u8]| {
        let f = |i: usize| f32::from_le_bytes(c[i..i + 4].try_into().unwrap());
        Spot { model: u64::from_le_bytes(c[..8].try_into().unwrap()), at: [f(8), f(12), f(16)] }
    };
    let all: Vec<Spot> = b[1..].chunks_exact(20).map(one).collect();
    all.iter().all(|s| s.at.iter().all(|f| f.is_finite())).then_some(all)
}

pub fn take(dollars: u32, spots: &[Spot]) -> Vec<u8> {
    let mut b = vec![ACT_TAKE];
    b.extend_from_slice(&dollars.to_le_bytes());
    put_spots(&mut b, spots);
    b
}

pub fn read_take(b: &[u8]) -> Option<(u32, Vec<Spot>)> {
    if b.len() < 6 || b[0] != ACT_TAKE {
        return None;
    }
    Some((u32::from_le_bytes(b[1..5].try_into().unwrap()), take_spots(&b[5..])?))
}

pub fn gone(spots: &[Spot]) -> Vec<u8> {
    let mut b = vec![MSG_GONE];
    put_spots(&mut b, spots);
    b
}

pub fn read_gone(b: &[u8]) -> Option<Vec<Spot>> {
    if b.first() != Some(&MSG_GONE) {
        return None;
    }
    take_spots(&b[1..])
}

/// One of the game's own people, held by a player.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Held {
    /// HELD_*.
    pub state: u8,
    /// The player's own number for this person.
    pub token: u16,
    /// 0: whoever is nearest (a bot has no people).
    pub model: u64,
    pub at: [f32; 3],
}

fn put_held(b: &mut Vec<u8>, h: &Held) {
    b.push(h.state);
    b.extend_from_slice(&h.token.to_le_bytes());
    b.extend_from_slice(&h.model.to_le_bytes());
    for f in h.at {
        b.extend_from_slice(&f.to_le_bytes());
    }
}

fn take_held(b: &[u8]) -> Option<Held> {
    if b.len() != 23 || b[0] > HELD_FIGHTS {
        return None;
    }
    let f = |i: usize| f32::from_le_bytes(b[i..i + 4].try_into().unwrap());
    let h = Held {
        state: b[0],
        token: u16::from_le_bytes([b[1], b[2]]),
        model: u64::from_le_bytes(b[3..11].try_into().unwrap()),
        at: [f(11), f(15), f(19)],
    };
    h.at.iter().all(|f| f.is_finite()).then_some(h)
}

pub fn hold(h: &Held) -> Vec<u8> {
    let mut b = vec![ACT_HOLD];
    put_held(&mut b, h);
    b
}

pub fn read_hold(b: &[u8]) -> Option<Held> {
    if b.first() != Some(&ACT_HOLD) {
        return None;
    }
    take_held(&b[1..])
}

pub fn held(by: u16, h: &Held) -> Vec<u8> {
    let mut b = vec![MSG_HELD];
    b.extend_from_slice(&by.to_le_bytes());
    put_held(&mut b, h);
    b
}

pub fn read_held(b: &[u8]) -> Option<(u16, Held)> {
    if b.len() < 3 || b[0] != MSG_HELD {
        return None;
    }
    Some((u16::from_le_bytes([b[1], b[2]]), take_held(&b[3..])?))
}

/// Something done to one of the crowd's people.
#[derive(Debug, Clone, Copy, PartialEq)]
pub struct Hurt {
    pub net: u16,
    /// HURT_*.
    pub how: u8,
    pub damage: u16,
}

fn take_hurt(b: &[u8]) -> Option<Hurt> {
    let &[n0, n1, how, d0, d1] = b else { return None };
    (how <= HURT_SHOT).then_some(Hurt { net: u16::from_le_bytes([n0, n1]), how, damage: u16::from_le_bytes([d0, d1]) })
}

pub fn hurt(h: &Hurt) -> Vec<u8> {
    let (n, d) = (h.net.to_le_bytes(), h.damage.to_le_bytes());
    vec![ACT_HURT, n[0], n[1], h.how, d[0], d[1]]
}

pub fn read_hurt(b: &[u8]) -> Option<Hurt> {
    b.split_first().filter(|(a, _)| **a == ACT_HURT).and_then(|(_, r)| take_hurt(r))
}

pub fn hurt_by(by: u16, h: &Hurt) -> Vec<u8> {
    let b = by.to_le_bytes();
    let mut v = vec![MSG_HURT, b[0], b[1]];
    v.extend_from_slice(&hurt(h)[1..]);
    v
}

pub fn read_hurt_by(b: &[u8]) -> Option<(u16, Hurt)> {
    let &[MSG_HURT, b0, b1, ref rest @ ..] = b else { return None };
    Some((u16::from_le_bytes([b0, b1]), take_hurt(rest)?))
}

pub fn car(net: u16, what: u8) -> Vec<u8> {
    let n = net.to_le_bytes();
    vec![ACT_CAR, n[0], n[1], what]
}

/// The car's entity and CAR_*.
pub fn read_car(b: &[u8]) -> Option<(u16, u8)> {
    let &[ACT_CAR, n0, n1, what] = b else { return None };
    (what <= CAR_TAKEN).then_some((u16::from_le_bytes([n0, n1]), what))
}

pub fn car_by(by: u16, net: u16, what: u8) -> Vec<u8> {
    let (b, n) = (by.to_le_bytes(), net.to_le_bytes());
    vec![MSG_CAR, b[0], b[1], n[0], n[1], what]
}

/// Who takes it, the car's entity, CAR_*.
pub fn read_car_by(b: &[u8]) -> Option<(u16, u16, u8)> {
    let &[MSG_CAR, b0, b1, n0, n1, what] = b else { return None };
    (what <= CAR_TAKEN).then_some((u16::from_le_bytes([b0, b1]), u16::from_le_bytes([n0, n1]), what))
}

/// At most this many crew mates in one MSG_CREW.
pub const MAX_CREW_POS: usize = 32;

pub fn crew_pos(mates: &[(u16, [f32; 3])]) -> Vec<u8> {
    let mates = &mates[..mates.len().min(MAX_CREW_POS)];
    let mut b = vec![MSG_CREW, mates.len() as u8];
    for (id, at) in mates {
        b.extend_from_slice(&id.to_le_bytes());
        for f in at {
            b.extend_from_slice(&f.to_le_bytes());
        }
    }
    b
}

pub fn read_crew_pos(b: &[u8]) -> Option<Vec<(u16, [f32; 3])>> {
    let &[MSG_CREW, n, ref rest @ ..] = b else { return None };
    if n as usize > MAX_CREW_POS || rest.len() != n as usize * 14 {
        return None;
    }
    let f = |c: &[u8], i: usize| f32::from_le_bytes(c[i..i + 4].try_into().unwrap());
    rest.chunks_exact(14)
        .map(|c| Some((u16::from_le_bytes([c[0], c[1]]), [f(c, 2), f(c, 6), f(c, 10)])))
        .map(|m| m.filter(|(_, at)| at.iter().all(|v| v.is_finite())))
        .collect()
}

/// CROWD_*, percent (at most 100), whether to say it.
pub fn read_crowd(b: &[u8]) -> Option<(u8, u8, bool)> {
    let &[ACT_CROWD, what, percent, say] = b else { return None };
    (what == CROWD_CARS && percent <= 100).then_some((what, percent, say != 0))
}

/// Nobody marks a place further out than this (the map is some 10 km across).
const MARK_MAX: f32 = 50_000.0;

fn put_mark(b: &mut Vec<u8>, at: Option<[f32; 3]>) {
    b.push(at.is_some() as u8);
    for f in at.unwrap_or_default() {
        b.extend_from_slice(&f.to_le_bytes());
    }
}

fn take_mark(b: &[u8]) -> Option<Option<[f32; 3]>> {
    if b.len() != 13 || b[0] > 1 {
        return None;
    }
    if b[0] == 0 {
        return Some(None);
    }
    let f = |i: usize| f32::from_le_bytes(b[i..i + 4].try_into().unwrap());
    let at = [f(1), f(5), f(9)];
    at.iter().all(|f| f.is_finite() && f.abs() <= MARK_MAX).then_some(Some(at))
}

pub fn mark(at: Option<[f32; 3]>) -> Vec<u8> {
    let mut b = vec![ACT_MARK];
    put_mark(&mut b, at);
    b
}

/// None: not a marker; Some(None): it was taken away.
pub fn read_mark(b: &[u8]) -> Option<Option<[f32; 3]>> {
    b.split_first().filter(|(a, _)| **a == ACT_MARK).and_then(|(_, r)| take_mark(r))
}

pub fn mark_by(by: u16, at: Option<[f32; 3]>) -> Vec<u8> {
    let i = by.to_le_bytes();
    let mut b = vec![MSG_MARK, i[0], i[1]];
    put_mark(&mut b, at);
    b
}

pub fn read_mark_by(b: &[u8]) -> Option<(u16, Option<[f32; 3]>)> {
    let &[MSG_MARK, b0, b1, ref rest @ ..] = b else { return None };
    Some((u16::from_le_bytes([b0, b1]), take_mark(rest)?))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn taking_a_car_and_the_crowd_round_trip() {
        assert_eq!(read_car(&car(1234, CAR_TAKEN)), Some((1234, CAR_TAKEN)));
        assert_eq!(read_car(&[ACT_CAR, 1, 2, 9]), None);
        assert_eq!(read_car_by(&car_by(3, 1234, CAR_REACH)), Some((3, 1234, CAR_REACH)));
        assert_eq!(read_crowd(&[ACT_CROWD, CROWD_CARS, 75, 1]), Some((CROWD_CARS, 75, true)));
        assert_eq!(read_crowd(&[ACT_CROWD, CROWD_PEOPLE, 75, 1]), None); // not to be set while playing
        assert_eq!(read_crowd(&[ACT_CROWD, CROWD_CARS, 101, 0]), None);
    }

    #[test]
    fn markers_round_trip() {
        for at in [None, Some([-1192.5, 102.25, 0.5])] {
            assert_eq!(read_mark(&mark(at)), Some(at));
            assert_eq!(read_mark_by(&mark_by(513, at)), Some((513, at)));
            for n in 0..mark(at).len() {
                assert_eq!(read_mark(&mark(at)[..n]), None, "cut at {n}");
            }
        }
        assert_eq!(read_mark(&mark(Some([f32::NAN, 0.0, 0.0]))), None);
        assert_eq!(read_mark(&mark(Some([0.0, 1e9, 0.0]))), None);
    }

    #[test]
    fn what_was_done_to_someone_round_trips() {
        let h = Hurt { net: 300, how: HURT_BLOW, damage: 12 };
        assert_eq!(read_hurt(&hurt(&h)), Some(h));
        assert_eq!(read_hurt_by(&hurt_by(7, &h)), Some((7, h)));
        assert_eq!(read_hurt(&hurt(&Hurt { how: 3, ..h })), None);
        assert_eq!(read_hurt(&hurt(&h)[..5]), None);
        assert_eq!(read_hurt_by(&hurt_by(7, &h)[..4]), None);
    }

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
            carry: 700,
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
        let spots = [Spot { model: 0xBE5D_F690_1672_317A, at: [-670.0, 1177.47, 3.03] }; 3];
        let t = take(420, &spots);
        assert_eq!(read_take(&t), Some((420, spots.to_vec())));
        assert_eq!(read_gone(&gone(&spots)), Some(spots.to_vec()));
        for n in 0..t.len() {
            assert_eq!(read_take(&t[..n]), None, "cut at {n}");
        }
        let h = Held { state: HELD_HELD, token: 513, model: 0x0BDD_FF4B, at: [-621.5, 1640.0, 3.0] };
        assert_eq!(read_hold(&hold(&h)), Some(h));
        assert_eq!(read_held(&held(4, &h)), Some((4, h)));
        for n in 0..hold(&h).len() {
            assert_eq!(read_hold(&hold(&h)[..n]), None, "cut at {n}");
        }
        assert_eq!(read_hold(&hold(&Held { at: [0.0, f32::INFINITY, 0.0], ..h })), None);
        let odd = take(1, &[Spot { model: 1, at: [f32::NAN, 0.0, 0.0] }]);
        assert_eq!(read_take(&odd), None);
        let mates = vec![(3, [1.0, 2.0, 3.0]), (9, [-5.5, 0.0, 10.0])];
        let c = crew_pos(&mates);
        assert_eq!(read_crew_pos(&c), Some(mates));
        assert_eq!(read_crew_pos(&crew_pos(&[])), Some(vec![]));
        assert_eq!(read_crew_pos(&c[..c.len() - 1]), None);
    }
}
