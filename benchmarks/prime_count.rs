fn count_primes(limit: u64) -> u64 {
    let mut count = 0u64;
    let mut n = 2u64;
    while n <= limit {
        let mut divisor = 2u64;
        while divisor * divisor <= n && n % divisor != 0 {
            divisor += 1;
        }
        if divisor * divisor > n {
            count += 1;
        }
        n += 1;
    }
    count
}

fn main() {
    let mut argv = std::env::args();
    if argv.len() != 2 {
        std::process::exit(2);
    }
    let limit = (argv.nth(1).unwrap().len() as u64) * 100_000;
    println!("{}", count_primes(limit));
}
