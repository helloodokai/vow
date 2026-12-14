use std::thread;

fn eval_a(i: usize, j: usize) -> f64 {
    let ij = i + j;
    1.0 / ((ij * (ij + 1) / 2 + i + 1) as f64)
}

fn par_rows(v: &[f64], out: &mut [f64], trans: bool) {
    let nt = thread::available_parallelism().map(|x| x.get()).unwrap_or(1) * 4;
    let n = v.len();
    let chunk = (n + nt - 1) / nt;
    thread::scope(|s| {
        for (c, part) in out.chunks_mut(chunk.max(1)).enumerate() {
            s.spawn(move || {
                for (k, o) in part.iter_mut().enumerate() {
                    let i = c * chunk + k;
                    let mut sum = 0.0;
                    for j in 0..n {
                        sum += if trans { eval_a(j, i) } else { eval_a(i, j) } * v[j];
                    }
                    *o = sum;
                }
            });
        }
    });
}

fn mul_atav(v: &[f64], tmp: &mut [f64], out: &mut [f64]) {
    par_rows(v, tmp, false);
    par_rows(tmp, out, true);
}

fn main() {
    let n: usize = std::env::args().nth(1).unwrap().parse().unwrap();
    let mut u = vec![1.0; n];
    let mut v = vec![0.0; n];
    let mut tmp = vec![0.0; n];
    for _ in 0..10 {
        mul_atav(&u, &mut tmp, &mut v);
        mul_atav(&v, &mut tmp, &mut u);
    }
    let (mut vbv, mut vv) = (0.0, 0.0);
    for i in 0..n { vbv += u[i] * v[i]; vv += v[i] * v[i]; }
    println!("{:.9}", (vbv / vv).sqrt());
}
