import gleam/float
import gleam/int
import gleam/io

type Ok

@external(erlang, "timer", "sleep")
fn sleep_ms(ms: Int) -> Ok

pub fn main(args: List(String)) -> Int {
  case args {
    [arg] ->
      case seconds(arg) {
        Ok(s) if s >=. 0.0 -> {
          sleep_ms(float.round(s *. 1000.0))
          0
        }
        _ -> {
          io.println_error("sleep: not a number of seconds: " <> arg)
          1
        }
      }
    _ -> {
      io.println_error("sleep: usage: sleep SECONDS")
      1
    }
  }
}

fn seconds(arg: String) -> Result(Float, Nil) {
  case int.parse(arg) {
    Ok(n) -> Ok(int.to_float(n))
    Error(_) -> float.parse(arg)
  }
}
