use std::io::Write;
use std::thread;

fn main() {
    let n: usize = std::env::args().nth(1).unwrap().parse().unwrap();
    let rb = (n + 7) / 8;
    let mut out = vec![0u8; rb * n];
    let inv = 2.0 / n as f64;
    let nt = thread::available_parallelism().map(|x| x.get()).unwrap_or(1) * 4;
    let rows_per = ((n + nt - 1) / nt).max(1);
    thread::scope(|s| {
        for (c, block) in out.chunks_mut(rows_per * rb).enumerate() {
            s.spawn(move || {
                for (r, row) in block.chunks_mut(rb).enumerate() {
                    let y = c * rows_per + r;
                    let ci = y as f64 * inv - 1.0;
                    for xb in 0..rb {
                        let mut byte = 0u8;
                        for bit in 0..8 {
                            let x = xb * 8 + bit;
                            byte <<= 1;
                            if x < n {
                                let cr = x as f64 * inv - 1.5;
                                let (mut zr, mut zi, mut tr, mut ti) = (0.0f64, 0.0f64, 0.0f64, 0.0f64);
                                let mut k = 0;
                                while k < 50 && tr + ti <= 4.0 {
                                    zi = 2.0 * zr * zi + ci;
                                    zr = tr - ti + cr;
                                    tr = zr * zr;
                                    ti = zi * zi;
                                    k += 1;
                                }
                                if tr + ti <= 4.0 { byte |= 1; }
                            }
                        }
                        row[xb] = byte;
                    }
                }
            });
        }
    });
    let mut o = std::io::stdout().lock();
    write!(o, "P4\n{} {}\n", n, n).unwrap();
    o.write_all(&out).unwrap();
}
