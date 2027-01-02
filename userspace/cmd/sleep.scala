import java.time.Duration

extension (value: Long)
  def ofUnit(unit: String): Either[String, Duration] =
    unit.toLowerCase().trim() match
      case "ms" => Right(Duration.ofMillis(value))
      case "s" => Right(Duration.ofSeconds(value))
      case "m" => Right(Duration.ofMinutes(value))
      case "h" => Right(Duration.ofHours(value))
      case _ => Left("invalid unit, supports ms | s | m | h")

@main def sleep(duration: Long, unit: String = "ms"): Unit =
  duration.ofUnit(unit) match
    case Left(err) => println(s"sleep: $err")
    case Right(d) => Thread.sleep(d)
