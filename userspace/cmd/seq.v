// seq [-s sep] [first [step]] last: prints the numbers from first (1) to
// last, step (1) apart, one per line or separated by sep. Whole numbers
// print as whole numbers; with a decimal point anywhere, as decimals with
// the most places any argument has.
import math
import os
import strings

fn usage() {
	eprintln('usage: seq [-s sep] [first [step]] last')
	exit(1)
}

// x with `places` decimal places, rounded.
fn fixed(x f64, places int) string {
	mut scale := i64(1)
	for _ in 0 .. places {
		scale *= 10
	}
	n := i64(math.round(math.abs(x) * f64(scale)))
	sign := if x < 0 && n != 0 { '-' } else { '' }
	if places == 0 {
		return '${sign}${n}'
	}
	frac := (n % scale).str()
	return '${sign}${n / scale}.${'0'.repeat(places - frac.len)}${frac}'
}

fn main() {
	mut args := os.args[1..].clone()
	mut sep := '\n'
	if args.len >= 2 && args[0] == '-s' {
		sep = args[1]
		args = args[2..].clone()
	}
	if args.len < 1 || args.len > 3 {
		usage()
	}
	mut places := 0
	for a in args {
		if !a.is_int() && a.count('.') == 1 {
			places = int_max(places, a.all_after('.').len)
		} else if !a.is_int() {
			eprintln('seq: not a number: ${a}')
			exit(1)
		}
	}
	first := if args.len > 1 { args[0].f64() } else { 1.0 }
	step := if args.len == 3 { args[1].f64() } else { 1.0 }
	last := args[args.len - 1].f64()
	if step == 0 {
		eprintln('seq: step can\'t be 0')
		exit(1)
	}
	mut out := strings.new_builder(256)
	// Counting steps, not adding them up, so decimals don't drift.
	mut i := 0
	for {
		x := first + f64(i) * step
		if (step > 0 && x > last + 1e-9) || (step < 0 && x < last - 1e-9) {
			break
		}
		if i > 0 {
			out.write_string(sep)
		}
		out.write_string(fixed(x, places))
		i++
	}
	if i > 0 {
		out.write_string('\n')
	}
	print(out.str())
}
