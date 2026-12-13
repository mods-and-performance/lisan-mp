//! Whose game runs the people and traffic where (docs/CROWD.md). A game only fills the streets around its own player,
//! so players apart each run their own; together, one of them does and the others show that one's.

/// Within this of someone who runs theirs, ours are theirs; from then on until this far away.
pub const JOIN_M: f32 = 100.0;
pub const LEAVE_M: f32 = 150.0;

pub struct Player {
    pub id: u16,
    /// `crowd=host`: before the others.
    pub first: bool,
    pub at: Option<[f32; 3]>,
    /// Whose streets they were in at the last look (None: their own).
    pub under: Option<u16>,
}

/// For each of `players`, whose streets they are in now (None: they run their own).
pub fn assign(players: &[Player]) -> Vec<(u16, Option<u16>)> {
    let mut order: Vec<&Player> = players.iter().collect();
    order.sort_by_key(|p| (!p.first, p.id));
    let mut running: Vec<(u16, [f32; 3])> = Vec::new();
    let mut out = Vec::new();
    for p in order {
        let Some(at) = p.at else {
            out.push((p.id, p.under.filter(|u| running.iter().any(|r| r.0 == *u))));
            continue;
        };
        let far = |r: &(u16, [f32; 3])| (r.1[0] - at[0]).hypot(r.1[1] - at[1]);
        // Still in the same one's, or else in the nearest one's.
        let same = running.iter().find(|r| Some(r.0) == p.under && far(r) <= LEAVE_M);
        let near = || running.iter().filter(|r| far(r) <= JOIN_M).min_by(|a, b| far(a).total_cmp(&far(b)));
        let under = same.or_else(near).map(|r| r.0);
        if under.is_none() {
            running.push((p.id, at));
        }
        out.push((p.id, under));
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn p(id: u16, first: bool, x: f32, under: Option<u16>) -> Player {
        Player { id, first, at: Some([x, 0.0, 0.0]), under }
    }
    fn of(v: &[Player]) -> Vec<(u16, Option<u16>)> {
        let mut r = assign(v);
        r.sort();
        r
    }

    #[test]
    fn apart_each_runs_their_own_and_together_one_does() {
        assert_eq!(of(&[p(1, false, 0.0, None), p(2, true, 500.0, None)]), [(1, None), (2, None)]);
        assert_eq!(of(&[p(1, false, 0.0, None), p(2, true, 90.0, None)]), [(1, Some(2)), (2, None)], "crowd=host goes first");
        assert_eq!(of(&[p(1, false, 0.0, None), p(2, false, 90.0, None)]), [(1, None), (2, Some(1))]);
    }

    #[test]
    fn the_edge_does_not_flicker() {
        assert_eq!(of(&[p(1, true, 0.0, None), p(2, false, 130.0, None)])[1], (2, None), "coming");
        assert_eq!(of(&[p(1, true, 0.0, None), p(2, false, 130.0, Some(1))])[1], (2, Some(1)), "going");
        assert_eq!(of(&[p(1, true, 0.0, None), p(2, false, 151.0, Some(1))])[1], (2, None));
    }

    #[test]
    fn nobody_is_under_one_who_runs_none() {
        // 1 runs; 2 is under 1; 3 is near 2 only: their own.
        assert_eq!(of(&[p(1, true, 0.0, None), p(2, false, 90.0, None), p(3, false, 180.0, None)]), [(1, None), (2, Some(1)), (3, None)]);
        // Theirs left the server.
        assert_eq!(of(&[p(2, false, 0.0, Some(1))]), [(2, None)]);
        let lost = Player { id: 2, first: false, at: None, under: Some(1) };
        assert_eq!(assign(&[lost]), [(2, None)]);
    }
}
