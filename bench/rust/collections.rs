use std::collections::HashMap;
fn main() {
    let n: usize = 5_000_000;
    let mut xs: Vec<i64> = Vec::new();
    let mut seed: u64 = 42;
    for _ in 0..n {
        seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1442695040888963407);
        xs.push(((seed >> 33) % 1_000_000) as i64);
    }
    let mut counts: HashMap<i64, i64> = HashMap::new();
    for &x in &xs { *counts.entry(x).or_insert(0) += 1; }
    xs.sort_unstable();
    let mut best = 0;
    for (_, &v) in &counts { if v > best { best = v; } }
    println!("{} {} {} {} {}", counts.len(), best, xs[0], xs[n - 1], xs[n / 2]);
}
