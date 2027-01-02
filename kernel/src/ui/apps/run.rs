use alloc::string::String;
use crate::ui::apps::{ACCENT, App, BG};

pub struct Run;

impl Run {
    pub fn new() -> Self { Run }
}

impl App for Run {
    fn title(&self) -> alloc::string::String {
        String::from("Run")
    }

    fn size(&self) -> (i32, i32) {
        (360, 180)
    }

    fn draw(&mut self, surface: &mut crate::ui::gfx::Surface) {
        surface.fill(BG);
        surface.draw_text(0, 0, "To be implemented", ACCENT, 4, 4);
    }
}
