#[derive(Clone)]
struct S0 {
    pub g0: i64,
    pub g1: Vec<S0>,
    pub g2: String,
}

impl S0 {
    pub fn new(mut p0: i64, mut p1: Vec<S0>, mut p2: String) -> S0 {
        return S0 { g0: 94i64, g1: p1, g2: String::from("/9),\"") };
    }

    pub fn m0(&mut self) {
        let mut v1: usize = 48usize;
        return;
    }

    pub fn m1(&self, p0: &String) -> Vec<i64> {
        print!("{}", String::from(". ,^9"));
        print!("");
        let mut v1: i64 = 127i64;
        while v1 > 0i64 {
            v1 -= 1i64;
            {
                while false && false {
                }
                print!("_");
                for v2 in 1usize.wrapping_sub(93usize).wrapping_mul(Vec::<usize>::new()[crate::na::nd::f2(&Vec::<usize>::new(), 97, 88u64, 1e-05)])..3usize {
                }
            }
        }
        let mut v3: u64 = 33u64;
        return vec![69i64; 15320930100291733017usize];
    }

    pub fn m2(&self) -> usize {
        print!(":");
        {
            print!("{}", "1");
            eprint!("*+@;{}\"9{{=a}}", bx::fmt_f(1e+300, 0));
        }
        crate::na::nd::f2(&vec![48usize, 96usize, 17598958490276374800usize], 1411724035 >> 34usize, 5u64, 100.0);
        return (18446744073709551615usize % crate::na::nd::f2(&Vec::<usize>::new(), 43, 93u64, 2.5)).wrapping_neg();
    }
}

mod na {
    #[derive(Clone)]
    pub struct S1 {
        pub g0: Vec<i64>,
        pub g1: usize,
    }

    impl S1 {
        pub fn m0(p0: u8, mut p1: bool) -> u8 {
            crate::f1(255u8, &S1 { g0: Vec::new(), g1: 25usize }, S1 { g0: Vec::new(), g1: 18446744073709551615usize }, 83usize.wrapping_add(80usize));
            print!("");
            return 79u8;
        }
    }

    pub mod nd {
        pub fn f2(p0: &Vec<usize>, p1: i32, mut p2: u64, p3: f64) -> usize {
            print!("{}_*:1>{:4}", 75usize, 24i64);
            {
                let mut v1: u64 = 18446744073709551615u64;
            }
            print!("_$>(0]>{}", crate::bx::fmt_f(0.5, 6));
            print!("Z:_%bb{}", 42usize);
            print!("{}{}\n$<", crate::bx::fmt_f(1.0 / 0.125, 10), vec![50u32; Vec::<usize>::new()[Vec::<usize>::new().len()]][18446744073709551615usize]);
            let mut v2: i64 = 1i64;
            return 29usize;
        }
    }
}

fn f1(mut p0: u8, p1: &crate::na::S1, mut p2: crate::na::S1, p3: usize) -> u8 {
    print!("{}{:<8}", String::from(""), 2147483647);
    return f1(83u8, p1, crate::na::S1 { g0: p1.g0.clone(), g1: 99usize }, p3 % 46usize);
}

fn f2(mut p0: Vec<u8>) -> S0 {
    print!("");
    p0 = Vec::new();
    p0[!10usize] = f1(255u8, &crate::na::S1 { g0: Vec::new(), g1: 18446744073709551615usize }, crate::na::S1 { g0: Vec::new(), g1: 17usize }, 63usize);
    return f2(p0.clone());
}

mod bx {
    pub fn fmt_f(x: f64, prec: usize) -> String {
        if x.is_nan() {
            if x.is_sign_negative() {
                return String::from("-nan");
            }
            return String::from("nan");
        }
        format!("{:.*}", prec, x)
    }
}
