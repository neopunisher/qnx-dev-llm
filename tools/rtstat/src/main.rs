//! rtstat: host-side analyzer for `rt_servo` cycle logs.
//!
//! Reads the per-cycle CSV written by `rt_servo --log` and, optionally, the
//! token timeline written by `devllm --token-log`. Reports deadline misses and
//! latency percentiles split into "LLM generating" and "LLM idle" windows, and
//! renders an SVG timeline (log-scale latency vs time, generation windows
//! shaded, deadline drawn). No dependencies, so it builds offline anywhere.
//!
//! Usage:
//!   rtstat report --cycles run.csv [--tokens tokens.csv] [--svg out.svg] [--title T]
//!   rtstat table  run1.csv run2.csv ...          (markdown comparison table)

use std::collections::BTreeMap;
use std::env;
use std::fmt::Write as _;
use std::fs;
use std::process::ExitCode;

#[derive(Clone, Copy, Debug)]
struct Cycle {
    release_ns: u64,
    wake_ns: u64,
    resp_ns: u64,
    skipped: u32,
    miss: bool,
    track_err_um: u32,
    /// false during the first 500 ms (start-up transient, excluded from tracking error)
    settled: bool,
}

#[derive(Debug, Default)]
struct RunMeta {
    platform: String,
    sched: String,
    period_ns: u64,
    deadline_ns: u64,
}

fn parse_meta(line: &str) -> RunMeta {
    // "# rt_servo platform=linux sched=SCHED_FIFO/80 cpu0 period_ns=1000000 deadline_ns=500000"
    let mut m = RunMeta::default();
    let body = line.trim_start_matches('#').trim();
    let mut sched = String::new();
    let mut in_sched = false;
    for tok in body.split_whitespace() {
        if let Some(v) = tok.strip_prefix("platform=") {
            m.platform = v.to_string();
            in_sched = false;
        } else if let Some(v) = tok.strip_prefix("sched=") {
            sched.push_str(v);
            in_sched = true;
        } else if let Some(v) = tok.strip_prefix("period_ns=") {
            m.period_ns = v.parse().unwrap_or(0);
            in_sched = false;
        } else if let Some(v) = tok.strip_prefix("deadline_ns=") {
            m.deadline_ns = v.parse().unwrap_or(0);
            in_sched = false;
        } else if in_sched {
            sched.push(' ');
            sched.push_str(tok);
        }
    }
    m.sched = sched;
    m
}

fn load_cycles(path: &str) -> Result<(RunMeta, Vec<Cycle>), String> {
    let text = fs::read_to_string(path).map_err(|e| format!("{path}: {e}"))?;
    let mut meta = RunMeta::default();
    let mut out = Vec::new();
    for line in text.lines() {
        if line.starts_with('#') {
            meta = parse_meta(line);
            continue;
        }
        if line.starts_with("cycle") || line.trim().is_empty() {
            continue;
        }
        let f: Vec<&str> = line.split(',').collect();
        if f.len() < 7 {
            return Err(format!("{path}: bad row: {line}"));
        }
        let p = |i: usize| -> Result<u64, String> {
            f[i].trim().parse::<u64>().map_err(|e| format!("{path}: {e} in {line}"))
        };
        out.push(Cycle {
            release_ns: p(1)?,
            wake_ns: p(2)?,
            resp_ns: p(3)?,
            skipped: p(4)? as u32,
            miss: p(5)? != 0,
            track_err_um: p(6)? as u32,
            settled: true,
        });
    }
    if out.is_empty() {
        return Err(format!("{path}: no cycles"));
    }
    let t0 = out[0].release_ns;
    for c in out.iter_mut() {
        c.settled = c.release_ns - t0 >= 500_000_000;
    }
    Ok((meta, out))
}

/// Generation windows [start_ns, end_ns) from the devllm token log.
fn load_windows(path: &str) -> Result<(Vec<(u64, u64)>, Vec<u64>), String> {
    let text = fs::read_to_string(path).map_err(|e| format!("{path}: {e}"))?;
    let mut starts: BTreeMap<u64, u64> = BTreeMap::new();
    let mut wins = Vec::new();
    let mut tokens = Vec::new();
    for line in text.lines().skip(1) {
        let f: Vec<&str> = line.split(',').collect();
        if f.len() < 4 {
            continue;
        }
        let (Ok(t), Ok(job)) = (f[0].parse::<u64>(), f[1].parse::<u64>()) else { continue };
        match f[2] {
            "start" => {
                starts.insert(job, t);
            }
            "end" => {
                if let Some(s) = starts.remove(&job) {
                    wins.push((s, t));
                }
            }
            "token" => tokens.push(t),
            _ => {}
        }
    }
    // a job still running at the end of the log
    for (_, s) in starts {
        wins.push((s, u64::MAX));
    }
    wins.sort();
    Ok((wins, tokens))
}

#[derive(Default, Clone)]
struct Summary {
    n: usize,
    misses: usize,
    skipped: u64,
    wake: Vec<u64>,
    resp: Vec<u64>,
    max_err_um: u32,
}

impl Summary {
    /// A miss is a response past the deadline; every skipped release is one
    /// more miss (same accounting as rt_servo's own summary).
    fn add(&mut self, c: &Cycle, deadline_ns: u64) {
        self.n += 1;
        if c.resp_ns > deadline_ns || (deadline_ns == 0 && c.miss) {
            self.misses += 1;
        }
        self.misses += c.skipped as usize;
        self.skipped += c.skipped as u64;
        self.wake.push(c.wake_ns);
        self.resp.push(c.resp_ns);
        if c.settled {
            self.max_err_um = self.max_err_um.max(c.track_err_um);
        }
    }
    fn finish(&mut self) {
        self.wake.sort_unstable();
        self.resp.sort_unstable();
    }
}

fn pct(sorted: &[u64], p: f64) -> f64 {
    if sorted.is_empty() {
        return f64::NAN;
    }
    let idx = ((p / 100.0) * (sorted.len() as f64 - 1.0)).round() as usize;
    sorted[idx.min(sorted.len() - 1)] as f64 / 1e3
}

fn in_window(t: u64, wins: &[(u64, u64)]) -> bool {
    // windows are sorted and non-overlapping (one generator thread)
    let i = wins.partition_point(|w| w.0 <= t);
    i > 0 && t < wins[i - 1].1
}

fn fmt_summary(label: &str, s: &Summary) -> String {
    if s.n == 0 {
        return format!("  {label:<14} (no cycles)\n");
    }
    format!(
        "  {label:<14} cycles {:>7}  misses {:>5} (skipped {:>4})  wake us: p50 {:>6.1} p99 {:>7.1} p99.9 {:>7.1} max {:>8.1}  resp max {:>8.1}  track err max {:.2} mm\n",
        s.n,
        s.misses,
        s.skipped,
        pct(&s.wake, 50.0),
        pct(&s.wake, 99.0),
        pct(&s.wake, 99.9),
        pct(&s.wake, 100.0),
        pct(&s.resp, 100.0),
        s.max_err_um as f64 / 1000.0
    )
}

fn svg_timeline(
    title: &str,
    meta: &RunMeta,
    cycles: &[Cycle],
    wins: &[(u64, u64)],
) -> String {
    let (w, h) = (1100.0_f64, 420.0_f64);
    let (ml, mr, mt, mb) = (70.0, 20.0, 62.0, 50.0);
    let pw = w - ml - mr;
    let ph = h - mt - mb;
    let t0 = cycles[0].release_ns;
    let t1 = cycles.last().unwrap().release_ns.max(t0 + 1);
    let span = (t1 - t0) as f64;
    // log10 axis 1 us .. 10 ms
    let (ylo, yhi) = (0.0_f64, 4.0_f64);
    let y_of = |us: f64| -> f64 {
        let v = us.max(1.0).log10().clamp(ylo, yhi);
        mt + ph - (v - ylo) / (yhi - ylo) * ph
    };
    let x_of = |t: u64| -> f64 { ml + (t.saturating_sub(t0)) as f64 / span * pw };

    let mut s = String::new();
    let _ = write!(
        s,
        r##"<svg xmlns="http://www.w3.org/2000/svg" width="{w}" height="{h}" viewBox="0 0 {w} {h}" font-family="Helvetica,Arial,sans-serif" font-size="12">
<rect width="100%" height="100%" fill="#ffffff"/>
<text x="{ml}" y="22" font-size="15" font-weight="bold" fill="#1f2328">{}</text>
<text x="{ml}" y="40" fill="#57606a">{} | {} | period {} us, deadline {} us | shaded = LLM generating</text>
"##,
        xml(title),
        xml(&meta.platform),
        xml(&meta.sched),
        meta.period_ns / 1000,
        meta.deadline_ns / 1000
    );
    // generation windows
    for &(a, b) in wins {
        if b <= t0 || a >= t1 {
            continue;
        }
        let xa = x_of(a.max(t0));
        let xb = x_of(b.min(t1));
        let _ = writeln!(
            s,
            r##"<rect x="{xa:.1}" y="{mt}" width="{:.1}" height="{ph}" fill="#ddf4ff"/>"##,
            (xb - xa).max(0.5)
        );
    }
    // horizontal reference lines + y labels
    for d in 0..=4 {
        let us = 10f64.powi(d);
        let y = y_of(us);
        let lab = if us >= 1000.0 { format!("{} ms", us / 1000.0) } else { format!("{us} us") };
        let _ = writeln!(
            s,
            r##"<line x1="{ml}" y1="{y:.1}" x2="{:.1}" y2="{y:.1}" stroke="#d0d7de" stroke-width="1"/><text x="{:.1}" y="{:.1}" text-anchor="end" fill="#57606a">{lab}</text>"##,
            ml + pw,
            ml - 6.0,
            y + 4.0
        );
    }
    // per-pixel-column envelope of wake latency: min..max band plus median line
    let cols = pw as usize;
    let mut buckets: Vec<Vec<u64>> = vec![Vec::new(); cols];
    let mut miss_col = vec![false; cols];
    for c in cycles {
        let i = (((c.release_ns - t0) as f64 / span) * (cols as f64 - 1.0)) as usize;
        let i = i.min(cols - 1);
        buckets[i].push(c.wake_ns);
        miss_col[i] |= c.resp_ns > meta.deadline_ns || c.skipped > 0;
    }
    let mut band = String::new();
    let mut median = String::new();
    for (i, b) in buckets.iter_mut().enumerate() {
        if b.is_empty() {
            continue;
        }
        b.sort_unstable();
        let x = ml + i as f64 + 0.5;
        let lo = y_of(b[0] as f64 / 1e3);
        let hi = y_of(*b.last().unwrap() as f64 / 1e3);
        let _ = write!(band, "M{x:.1},{lo:.1}V{:.1}", hi.min(lo - 0.8));
        let med = y_of(b[b.len() / 2] as f64 / 1e3);
        let _ = write!(median, "{}{x:.1},{med:.1}", if median.is_empty() { "M" } else { "L" });
    }
    let _ = writeln!(s, r##"<path d="{band}" stroke="#80ccff" stroke-width="1"/>"##);
    let _ = writeln!(s, r##"<path d="{median}" stroke="#0550ae" stroke-width="1.2" fill="none"/>"##);
    for (i, m) in miss_col.iter().enumerate() {
        if *m {
            let x = ml + i as f64 + 0.5;
            let _ = writeln!(
                s,
                r##"<line x1="{x:.1}" y1="{:.1}" x2="{x:.1}" y2="{:.1}" stroke="#cf222e" stroke-width="1"/>"##,
                mt - 8.0,
                mt - 1.0
            );
        }
    }
    // deadline
    let yd = y_of(meta.deadline_ns as f64 / 1e3);
    let _ = writeln!(
        s,
        r##"<line x1="{ml}" y1="{yd:.1}" x2="{:.1}" y2="{yd:.1}" stroke="#cf222e" stroke-width="1.5" stroke-dasharray="6,4"/><text x="{:.1}" y="{:.1}" text-anchor="end" fill="#cf222e">deadline</text>"##,
        ml + pw,
        ml + pw - 4.0,
        yd - 4.0
    );
    // x axis
    let secs = span / 1e9;
    let step = if secs > 120.0 { 30.0 } else if secs > 30.0 { 10.0 } else { 5.0 };
    let mut t = 0.0;
    while t <= secs + 1e-9 {
        let x = ml + t / secs * pw;
        let _ = writeln!(
            s,
            r##"<text x="{x:.1}" y="{:.1}" text-anchor="middle" fill="#57606a">{t:.0}s</text>"##,
            mt + ph + 18.0
        );
        t += step;
    }
    let _ = writeln!(
        s,
        r##"<text x="{ml}" y="{:.1}" fill="#57606a">light blue: min-max wake latency per pixel column, dark blue: median, red ticks (top): columns with a deadline miss, log scale</text>"##,
        h - 8.0
    );
    s.push_str("</svg>\n");
    s
}

fn xml(s: &str) -> String {
    s.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;")
}

fn report(args: &[String]) -> Result<u8, String> {
    let mut cycles_path = None;
    let mut tokens_path = None;
    let mut svg_path = None;
    let mut title = String::from("rt_servo deadline report");
    let mut it = args.iter();
    while let Some(a) = it.next() {
        match a.as_str() {
            "--cycles" => cycles_path = it.next().cloned(),
            "--tokens" => tokens_path = it.next().cloned(),
            "--svg" => svg_path = it.next().cloned(),
            "--title" => title = it.next().cloned().unwrap_or_default(),
            other => return Err(format!("unknown argument {other}")),
        }
    }
    let cycles_path = cycles_path.ok_or("--cycles is required")?;
    let (meta, cycles) = load_cycles(&cycles_path)?;
    let (wins, tokens) = match &tokens_path {
        Some(p) => load_windows(p)?,
        None => (Vec::new(), Vec::new()),
    };

    let mut all = Summary::default();
    let mut gen = Summary::default();
    let mut idle = Summary::default();
    for c in &cycles {
        all.add(c, meta.deadline_ns);
        if !wins.is_empty() {
            if in_window(c.release_ns, &wins) {
                gen.add(c, meta.deadline_ns)
            } else {
                idle.add(c, meta.deadline_ns)
            }
        }
    }
    all.finish();
    gen.finish();
    idle.finish();

    let dur = (cycles.last().unwrap().release_ns - cycles[0].release_ns) as f64 / 1e9;
    println!("{title}");
    println!(
        "  {} | {} | period {} us | deadline {} us | {:.1} s",
        meta.platform,
        meta.sched,
        meta.period_ns / 1000,
        meta.deadline_ns / 1000,
        dur
    );
    print!("{}", fmt_summary("all", &all));
    if !wins.is_empty() {
        let gen_s: f64 = wins
            .iter()
            .map(|&(a, b)| {
                let end = b.min(cycles.last().unwrap().release_ns);
                end.saturating_sub(a.max(cycles[0].release_ns)) as f64 / 1e9
            })
            .sum();
        println!(
            "  LLM: {} generation windows, {} tokens, {:.1} s generating ({:.0}% of run)",
            wins.len(),
            tokens.len(),
            gen_s,
            100.0 * gen_s / dur
        );
        print!("{}", fmt_summary("LLM generating", &gen));
        print!("{}", fmt_summary("LLM idle", &idle));
    }
    if let Some(p) = svg_path {
        fs::write(&p, svg_timeline(&title, &meta, &cycles, &wins)).map_err(|e| format!("{p}: {e}"))?;
        println!("  wrote {p}");
    }
    Ok(if all.misses == 0 { 0 } else { 3 })
}

fn table(paths: &[String]) -> Result<u8, String> {
    println!("| run | sched | cycles | misses | skipped | wake p50 (us) | wake p99.9 (us) | wake max (us) | resp max (us) |");
    println!("|---|---|---:|---:|---:|---:|---:|---:|---:|");
    for p in paths {
        let (meta, cycles) = load_cycles(p)?;
        let mut s = Summary::default();
        cycles.iter().for_each(|c| s.add(c, meta.deadline_ns));
        s.finish();
        let name = p.rsplit('/').next().unwrap_or(p);
        println!(
            "| {} | {} | {} | {} | {} | {:.1} | {:.1} | {:.1} | {:.1} |",
            name,
            meta.sched,
            s.n,
            s.misses,
            s.skipped,
            pct(&s.wake, 50.0),
            pct(&s.wake, 99.9),
            pct(&s.wake, 100.0),
            pct(&s.resp, 100.0)
        );
    }
    Ok(0)
}

fn main() -> ExitCode {
    let args: Vec<String> = env::args().skip(1).collect();
    let res = match args.first().map(String::as_str) {
        Some("report") => report(&args[1..]),
        Some("table") => table(&args[1..]),
        _ => Err("usage: rtstat report --cycles run.csv [--tokens tokens.csv] [--svg out.svg] [--title T]\n       rtstat table run1.csv run2.csv ...".into()),
    };
    match res {
        Ok(code) => ExitCode::from(code),
        Err(e) => {
            eprintln!("rtstat: {e}");
            ExitCode::from(2)
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn meta_parses_multiword_sched() {
        let m = parse_meta("# rt_servo platform=linux sched=SCHED_FIFO/80 cpu0 period_ns=1000000 deadline_ns=500000");
        assert_eq!(m.platform, "linux");
        assert_eq!(m.sched, "SCHED_FIFO/80 cpu0");
        assert_eq!(m.period_ns, 1_000_000);
        assert_eq!(m.deadline_ns, 500_000);
    }

    #[test]
    fn windows_membership() {
        let w = vec![(10, 20), (30, 40)];
        assert!(!in_window(5, &w));
        assert!(in_window(10, &w));
        assert!(in_window(19, &w));
        assert!(!in_window(20, &w));
        assert!(in_window(35, &w));
        assert!(!in_window(45, &w));
    }

    #[test]
    fn miss_accounting_matches_rt_servo() {
        let mk = |resp_us: u64, skipped: u32| Cycle {
            release_ns: 0, wake_ns: 1000, resp_ns: resp_us * 1000, skipped,
            miss: resp_us > 500 || skipped > 0, track_err_um: 0, settled: true,
        };
        let mut s = Summary::default();
        s.add(&mk(10, 0), 500_000);
        s.add(&mk(600, 0), 500_000); // late
        s.add(&mk(10, 2), 500_000);  // two lost releases, this one on time
        s.add(&mk(700, 1), 500_000); // late and one lost release
        assert_eq!(s.misses, 1 + 2 + 2);
        assert_eq!(s.skipped, 3);
    }

    #[test]
    fn percentile_bounds() {
        let v: Vec<u64> = (1..=1000).map(|x| x * 1000).collect();
        assert_eq!(pct(&v, 0.0), 1.0);
        assert_eq!(pct(&v, 100.0), 1000.0);
        assert!((pct(&v, 50.0) - 500.0).abs() <= 1.0);
    }
}
