fn fannkuch(n: usize) -> (i64, i64) {
    let mut perm = [0usize; 16];
    let mut perm1 = [0usize; 16];
    let mut count = [0usize; 16];
    for i in 0..n { perm1[i] = i; }
    let (mut maxflips, mut checksum, mut permcount) = (0i64, 0i64, 0i64);
    let mut r = n;
    loop {
        while r != 1 { count[r - 1] = r; r -= 1; }
        perm = perm1;
        let mut flips = 0i64;
        let mut k = perm[0];
        while k != 0 {
            let (mut i, mut j) = (0, k);
            while i < j { perm.swap(i, j); i += 1; j -= 1; }
            flips += 1;
            k = perm[0];
        }
        maxflips = maxflips.max(flips);
        if permcount % 2 == 0 { checksum += flips; } else { checksum -= flips; }
        loop {
            if r == n { return (checksum, maxflips); }
            let p0 = perm1[0];
            for i in 0..r { perm1[i] = perm1[i + 1]; }
            perm1[r] = p0;
            count[r] -= 1;
            if count[r] > 0 { break; }
            r += 1;
        }
        permcount += 1;
    }
}

fn main() {
    let n: usize = std::env::args().nth(1).unwrap().parse().unwrap();
    let (c, m) = fannkuch(n);
    println!("{}\nPfannkuchen({}) = {}", c, n, m);
}
