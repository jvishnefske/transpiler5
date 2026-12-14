mod nb {
    pub mod nc {
        pub mod na {
            #[derive(Clone)]
            pub struct S0 {
                pub g0: u8,
            }

            impl S0 {
                pub fn new(mut p0: u8) -> S0 {
                    return S0 { g0: 111u8 };
                }

                pub fn m0(&mut self, mut p0: u8, mut p1: Vec<i8>, mut p2: usize) -> i64 {
                    p2 = 14334967731081805905usize;
                    self.g0 = 50u8;
                    p1.resize(18usize, 46i8);
                    self.g0 = p0;
                    return !((95i64 + 5936621417724392654i64) << (1264362550 - 2147483647));
                }

                pub fn m1(&self, p0: &S0, mut p1: i64, mut p2: Vec<i8>) -> Vec<i32> {
                    p1 = 1i64;
                    {
                        eprint!("{}", crate::bx::substr_from(&crate::bx::substr_from(&String::new(), 76usize), 68usize));
                        p2[18446744073709551615usize >> 9223372036854775807i64] = crate::bx::byte_at(&String::from("Y$"), 52usize);
                    }
                    print!("!{{{}X0@ ", -Vec::<i32>::new()[!78usize]);
                    let mut v1: i8 = 127i8;
                    return vec![2147483647; 12927799693260410538usize];
                }

                pub fn m2(&mut self, p0: usize) {
                    print!("");
                    while 18370026525133492499u64 < 47u64 {
                        print!("");
                    }
                    let mut v1: f64 = vec![4294967295u32][Vec::<String>::new().len()] as f64;
                    print!("{}b]b$\"?", crate::bx::fmt_f(123.25, 0));
                    *self = S0::new(3837274503u32 as u8);
                }
            }

            pub fn f1(mut p0: Vec<i8>, p1: &mut Vec<usize>, p2: Vec<u8>) -> Vec<i64> {
                print!("aZ(`^\\!\"Y");
                let v1: Vec<Vec<i32>> = vec![vec![37 << 69, 2147483647], vec![Vec::<i32>::new()[23usize.wrapping_sub(84usize)]; 96usize], vec![1680603714]];
                print!("{}Z\"|^\\:!b{:<3}", ")<%]", 73i64);
                if false {
                }
                return vec![671314603022824244i64, (9223372036854775807i64 << 97850419) - Vec::<i64>::new()[38usize]];
            }
        }
    }
}

mod na {
    pub mod nd {
        #[derive(Clone)]
        pub struct S1 {
            pub g0: Vec<crate::nb::nc::na::S0>,
            pub g1: crate::nb::nc::na::S0,
        }

        impl S1 {
            pub fn m0(&self, mut p0: u64, p1: u64) -> u8 {
                let mut v1: i64 = 9223372036854775807i64;
                while false {
                    crate::f1(33u32);
                }
                return 185u8;
            }

            pub fn m1(&mut self, p0: &mut S1) -> Vec<i64> {
                p0.g1.m2(65usize);
                let mut v1: Vec<i64> = Vec::new();
                return v1;
                return vec![Vec::<i64>::new()[47usize] ^ (52i64 % 93i64), 2003598089476672063i64 << 77u32 << (53i64 >> 58u64)];
            }
        }

        pub fn f2(p0: &u32, p1: u8, p2: &mut i32, p3: S1) -> bool {
            for v1 in p3.g0.iter() {
                while false {
                    for v2 in -36..1796269370 {
                        let mut v3: crate::nb::nc::na::S0 = crate::nb::nc::na::S0::new(89u8);
                        let mut v4: Vec<i64> = Vec::new();
                    }
                    if *p0 == 0u32 {
                        return true;
                        print!("->ac");
                        print!("{:11}{}", (0u64 ^ 91u64).wrapping_neg(), String::from(""));
                    }
                }
                let mut v5: String = String::from(".0");
                if *p0 > 7u32 {
                    return f2(&1490581366u32, Vec::<u8>::new()[18446744073709551615usize], p2, p3.clone());
                }
            }
            let mut v6: crate::nb::nc::na::S0 = crate::nb::nc::na::S0::new(p3.g1.g0);
            print!("<{{a9\\\nZcc%, {:9}", 4294967295u32.wrapping_sub(*p0) << 61u32);
            v6.m2(63usize);
            return (10i64 >= 49i64) || true;
        }
    }
}

fn f1(mut p0: u32) -> crate::na::nd::S1 {
    print!("c>0(");
    let v1: Vec<u8> = Vec::new();
    let mut v2: crate::nb::nc::na::S0 = crate::nb::nc::na::S0::new(175u8);
    return crate::na::nd::S1 { g0: Vec::new(), g1: crate::nb::nc::na::S0::new(182u8) };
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

    pub fn byte_at(s: &str, i: usize) -> i8 {
        if i == s.len() {
            return 0;
        }
        s.as_bytes()[i] as i8
    }

    pub fn substr_from(s: &str, pos: usize) -> String {
        assert!(pos <= s.len(), "bx::substr_from: position past the end (std::out_of_range in C++)");
        String::from(&s[pos..])
    }
}
