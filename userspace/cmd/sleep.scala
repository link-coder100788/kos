import java.time.Duration

extension (d: Duration.type)
  def ofUnit(duration: Long, unit: String): Either[String, Duration] =
    unit.toLowerCase().trim() match
      case "ms" => Right(Duration.ofMillis(duration))
      case "s" => Right(Duration.ofSeconds(duration))
      case "m" => Right(Duration.ofMinutes(duration))
      case "h" => Right(Duration.ofHours(duration))
      _ => Left("invalid unit, supports ms | s | m | h")

@main def sleep(duration: Long, unit: String = "ms"): Unit =
  Duration.ofUnit(duration, unit) match
    case Left(err) => println(s"sleep: $err")
    case Right(d) => Thread.sleep(d)
