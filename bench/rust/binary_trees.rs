struct Node { kids: Option<(Box<Node>, Box<Node>)> }

fn make_tree(d: i64) -> Box<Node> {
    if d == 0 { return Box::new(Node { kids: None }); }
    Box::new(Node { kids: Some((make_tree(d - 1), make_tree(d - 1))) })
}

fn check(t: &Node) -> i64 {
    match &t.kids { None => 1, Some((l, r)) => 1 + check(l) + check(r) }
}

fn main() {
    let n: i64 = std::env::args().nth(1).unwrap().parse().unwrap();
    let min_depth = 4;
    let max_depth = std::cmp::max(min_depth + 2, n);
    {
        let s = make_tree(max_depth + 1);
        println!("stretch tree of depth {}\t check: {}", max_depth + 1, check(&s));
    }
    let long_lived = make_tree(max_depth);
    let mut d = min_depth;
    while d <= max_depth {
        let iters = 1i64 << (max_depth - d + min_depth);
        let mut sum = 0;
        for _ in 0..iters { sum += check(&make_tree(d)); }
        println!("{}\t trees of depth {}\t check: {}", iters, d, sum);
        d += 2;
    }
    println!("long lived tree of depth {}\t check: {}", max_depth, check(&long_lived));
}
