//! holdup's rides: the bot gets in beside the player when they get into a car, out when they do, and takes the wheel when
//! asked ("rosa drive"). It only says which seat it is in: it has no map. The player's own game drives the car then,
//! as it drives its traffic (client/chauffeur.h).

pub const WHEEL: i8 = -1;
/// The player sits this long before we get in, and is out this long before we follow.
const IN_MS: u64 = 800;
const OUT_MS: u64 = 400;
/// We get in from this near; at the wheel, we wait for a player this near.
const REACH_M: f32 = 30.0;
const WAIT_M: f32 = 40.0;

/// What there is to know this step.
pub struct Now {
    pub ms: u64,
    /// The car and seat the player is in.
    pub theirs: Option<(u16, i8)>,
    /// A passenger seat nobody is in, in that car.
    pub free: Option<i8>,
    /// Our car (the one we are in, else the player's, else their last) is there; how far from us, and from the player.
    pub there: bool,
    pub ours_m: f32,
    pub theirs_m: f32,
    /// A gun up, a fight, a theft: not now.
    pub busy: bool,
}

#[derive(Default)]
pub struct Ride {
    /// The car and seat we are in.
    pub seat: Option<(u16, i8)>,
    /// The car the player was last in.
    pub last: Option<u16>,
    /// Asked to drive: as soon as the wheel is free.
    pub drive: bool,
    since: Option<u64>,
    left: Option<u64>,
}

impl Ride {
    pub fn car(&self) -> Option<u16> {
        self.seat.map(|s| s.0).or(self.last)
    }

    /// The player sat down or got out, before `step` looks at their car.
    pub fn player(&mut self, theirs: Option<(u16, i8)>, ms: u64) {
        match theirs {
            Some((net, _)) => {
                if self.last != Some(net) {
                    self.since = None;
                }
                self.last = Some(net);
                self.since.get_or_insert(ms);
                self.left = None;
            }
            None => {
                self.since = None;
                self.left.get_or_insert(ms);
            }
        }
    }

    pub fn out(&mut self) {
        self.seat = None;
        self.drive = false;
    }

    pub fn step(&mut self, n: &Now) {
        let left = self.left.is_some_and(|t| n.ms - t >= OUT_MS);
        if !n.there {
            return self.out();
        }
        match self.seat {
            None if n.busy => {}
            None if self.drive && left && n.theirs_m < WAIT_M => {
                self.seat = self.last.map(|net| (net, WHEEL));
                self.drive = false;
            }
            None => {
                if let (Some((net, _)), Some(free), true) = (n.theirs, n.free, self.since.is_some_and(|t| n.ms - t >= IN_MS)) {
                    if n.ours_m < REACH_M {
                        self.seat = Some((net, free));
                    }
                }
            }
            Some((net, WHEEL)) => match n.theirs {
                // They took the wheel back, or another car.
                Some((c, s)) if c == net && s == WHEEL => self.seat = n.free.map(|f| (net, f)),
                Some((c, _)) if c != net => self.out(),
                None if n.theirs_m > WAIT_M => self.out(),
                _ => self.drive = false,
            },
            Some((net, _)) => match n.theirs {
                Some((c, _)) if c == net => {}
                None if self.drive && left => {
                    self.seat = Some((net, WHEEL));
                    self.drive = false;
                }
                None if !left => {}
                _ => self.out(),
            },
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn go(r: &mut Ride, ms: u64, theirs: Option<(u16, i8)>) -> Option<(u16, i8)> {
        r.player(theirs, ms);
        r.step(&Now { ms, theirs, free: Some(0), there: r.car().is_some(), ours_m: 3.0, theirs_m: 3.0, busy: false });
        r.seat
    }

    #[test]
    fn in_and_out_with_the_player() {
        let mut r = Ride::default();
        assert_eq!(go(&mut r, 0, None), None);
        assert_eq!(go(&mut r, 1000, Some((7, -1))), None, "not at once");
        assert_eq!(go(&mut r, 1900, Some((7, -1))), Some((7, 0)));
        assert_eq!(go(&mut r, 60_000, Some((7, -1))), Some((7, 0)));
        assert_eq!(go(&mut r, 60_100, None), Some((7, 0)));
        assert_eq!(go(&mut r, 60_600, None), None, "out with them");
        assert_eq!(go(&mut r, 90_000, None), None, "and does not drive unasked");
    }

    #[test]
    fn takes_the_wheel_when_asked_and_gives_it_back() {
        let mut r = Ride::default();
        go(&mut r, 0, Some((7, -1)));
        go(&mut r, 1000, Some((7, -1)));
        r.drive = true;
        assert_eq!(go(&mut r, 2000, Some((7, -1))), Some((7, 0)), "they still sit there");
        go(&mut r, 3000, None);
        assert_eq!(go(&mut r, 3500, None), Some((7, WHEEL)));
        assert_eq!(go(&mut r, 9000, Some((7, 0))), Some((7, WHEEL)), "the player beside us");
        assert_eq!(go(&mut r, 99_000, None), Some((7, WHEEL)), "they got out: we wait");
        assert_eq!(go(&mut r, 99_500, Some((7, -1))), Some((7, 0)));
        // From the pavement too.
        let mut r = Ride { last: Some(7), drive: true, ..Default::default() };
        go(&mut r, 0, None);
        assert_eq!(go(&mut r, 500, None), Some((7, WHEEL)));
        // Another car of theirs.
        assert_eq!(go(&mut r, 1000, Some((8, -1))), None);
    }

    #[test]
    fn a_car_that_is_gone_puts_us_out() {
        let mut r = Ride { seat: Some((7, 0)), last: Some(7), ..Default::default() };
        r.step(&Now { ms: 0, theirs: None, free: None, there: false, ours_m: 0.0, theirs_m: 0.0, busy: false });
        assert_eq!(r.seat, None);
    }
}
