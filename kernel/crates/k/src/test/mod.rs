//! The compiler's tests. They run inside the kernel at boot (`make test`),
//! which supplies a [`Harness`]: how to print and how to run one test.

pub mod full_test;

use core::fmt;

pub trait Test {
    fn name(&self) -> &'static str;
    fn call(&self);
}

impl<T> Test for T
where T: Fn(),
{
    fn name(&self) -> &'static str {
        core::any::type_name::<T>()
    }
    fn call(&self) {
        self()
    }
}

pub trait Harness {
    fn print(&self, args: fmt::Arguments);
    /// Runs one test, announcing and counting it.
    fn run(&self, test: &dyn Test);
}

/// Runs `tests`, announcing how many, and prints `footer` (if any) after.
pub fn run_all(h: &dyn Harness, tests: &[&dyn Test], footer: Option<&str>) {
    h.print(format_args!("Running {} tests", tests.len()));
    for test in tests {
        h.run(*test);
    }
    if let Some(footer) = footer {
        h.print(format_args!("{}", footer));
    }
}
