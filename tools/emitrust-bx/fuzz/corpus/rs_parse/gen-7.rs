#[derive(Clone)]
struct S0 {
    pub g0: i64,
    pub g1: Vec<S0>,
    pub g2: usize,
    pub g3: Vec<i64>,
}

impl S0 {
    pub fn m0(p0: &Vec<i32>, p1: i64, p2: &[S1], mut p3: &[S2]) {
        print!("{:012}", 2147483647);
        return;
        return;
        print!("<\"");
    }

    pub fn m1() -> u64 {
        print!("{}{:010}{}", 19u32 % 2u32 % 4294967295u32.wrapping_neg(), 87i64, bx::chr(crate::nb::nc::na::f1()));
        let mut v1: Vec<i64> = Vec::new();
        {
            eprint!("{}{}[Y1 ~", bx::chr(65), bx::fmt_f((1.0 / 123.25) * 1e+300, 2));
        }
        return 62u64.wrapping_add(85u64).wrapping_neg().wrapping_neg();
    }

    pub fn m2(&self, mut p0: u64, mut p1: usize, mut p2: &mut [u8], p3: &mut [f64]) -> String {
        S0::m1();
        print!("\"Z\n#]b\t\\");
        return String::from("Y1=0");
    }
}

#[derive(Clone)]
struct S1 {
    pub g0: S0,
}

impl S1 {
    pub fn m0(p0: &S2) -> bool {
        print!("%9{}", String::from(" +&"));
        return !true;
    }
}

#[derive(Clone)]
struct S2 {
    pub g0: S0,
    pub g1: String,
    pub g2: S0,
}

impl S2 {
    pub fn m0(&self, mut p0: i64, mut p1: u8, p2: &mut Vec<i64>, p3: &mut [Vec<i32>]) {
        let q1: &[S2] = std::slice::from_ref(self);
        p1 = 8370644020634206890u64 as u8;
        p2[90usize.wrapping_sub(14usize)] -= 1i64;
        p2.push(self.g0.g0);
        p3[18446744073709551615usize.wrapping_mul(18446744073709551615usize)].push(Vec::<i32>::new()[q1[0usize].g0.g2 | 99usize] % 86);
        for mut v1 in self.g0.g3.iter().copied() {
            p3[0usize].push(2147483647);
            p2[57usize % 83usize] = (q1[0usize].g2.g0 - p0) ^ !1304605619120388454i64;
        }
        p2.push(64i64);
        q1[0usize].m0(self.g0.g0, 14u8, p2, &mut p3[67usize..]);
        p2.resize(57usize << 42, 23i64 % p0);
    }

    pub fn m1(&mut self, mut p0: i64, p1: u32, mut p2: f64) -> i64 {
        self.m1(11i64, p1, p2);
        *self = S2 { g0: S0 { g0: Vec::<i64>::new()[79usize << p0], g1: vec![S0 { g0: p0, g1: Vec::new(), g2: 5usize, g3: Vec::new() }, S0 { g0: p0, g1: Vec::new(), g2: 18446744073709551615usize, g3: Vec::new() }, S0 { g0: p0, g1: Vec::new(), g2: 18446744073709551615usize, g3: Vec::new() }], g2: 17999135611547678252usize, g3: Vec::new() }, g1: String::new() + &String::new(), g2: S0 { g0: 9223372036854775807i64, g1: Vec::new(), g2: 86usize, g3: vec![p0, p0, 3675514322853840702i64] } };
        self.g0.g1.pop().unwrap();
        return p0;
    }
}

mod nb {
    pub fn f2(p0: &Vec<i8>, mut p1: bool) -> Vec<i64> {
        print!("{}", crate::bx::chr(74));
        let mut v1: crate::S2 = crate::S2 { g0: crate::S0 { g0: 9223372036854775807i64 >> 58u64, g1: vec![crate::S0 { g0: 73i64, g1: Vec::new(), g2: 8279529517580348704usize, g3: Vec::new() }], g2: 96usize, g3: Vec::new() }, g1: crate::bx::substr_from(&String::from("'>"), 11usize) + &String::new(), g2: crate::S0 { g0: 6401117268241863454i64, g1: Vec::new(), g2: String::new().len(), g3: vec![50i64, 1486462649697505340i64, 51i64] } };
        print!("{})+\"9&|~", 29u64 & (true as u64));
        return f2(p0, true);
    }

    pub mod nc {
        pub mod na {
            pub fn f1() -> i32 {
                print!("1{}\n +b*?", crate::bx::fmt_f(6.02e+23 + (6.02e+23 / 1.0), 6));
                print!("++");
                {
                    print!("{}", 63i64.to_string() + &String::new());
                    print!("']'\nZ@:||a@");
                    if (22i64.to_string() + &String::new()) == "(#(Z," {
                    }
                }
                return 76;
            }
        }
    }
}

mod na {
    pub mod nc {
        pub mod nd {
            fn f2(mut p0: u8, mut p1: u8, p2: u8, p3: &crate::S0) -> i64 {
                let mut v1: Vec<usize> = vec![19usize; !18446744073709551615usize];
                return 81i64;
            }
        }
    }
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

    pub fn chr(x: i32) -> char {
        let b: u8 = x as u8;
        assert!(b < 128, "bx::chr: printf %c of a non-ASCII byte is outside the subset");
        b as char
    }

    pub fn substr_from(s: &str, pos: usize) -> String {
        assert!(pos <= s.len(), "bx::substr_from: position past the end (std::out_of_range in C++)");
        String::from(&s[pos..])
    }
}
