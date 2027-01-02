package dev.noahpegna.kosexec

import java.nio.file.Path
import java.time.Duration

enum AccelMode:
  case TCG
  case HVF

object AccelMode:
  def parse(from: String): Either[String, AccelMode] =
    from match
      case "tcg" => Right(AccelMode.TCG)
      case "hvf" => Right(AccelMode.HVF)
      case _ => Left(s"invalid accel mode: $from")

case class Options(
  disk: Path,
  fresh: Boolean,
  user: String,
  password: String,
  rootPassword: String,
  script: Option[Path],
  timeout: Duration,
  bootTimeout: Duration,
  accel: AccelMode,
  logFile: Option[Path],
  keepDisk: Boolean,
  verbose: Boolean
)

object Options:
  def default(): Options =
    Options(
      disk = Path.of("disk.img"),
      fresh = false,
      user = sys.env.get("KOS_USER").getOrElse("kos"),
      password = sys.env.get("KOS_PASSWORD").getOrElse("kos"),
      rootPassword = sys.env.get("KOS_ROOT_PASSWORD").getOrElse("kos"),
      script = None,
      timeout = Duration.ofSeconds(120),
      bootTimeout = Duration.ofSeconds(60),
      accel = AccelMode.HVF,
      logFile = None,
      keepDisk = false,
      verbose = false,
    )

  def parse(args: String*): (Options, Seq[String]) =
    var options = Options.default()
    var i = 0
    while i < args.length do
      args(i) match
        case "--disk" =>
          options = options.copy(disk = Path.of(args(i + 1)))
          i += 2
        case "--fresh" =>
          options = options.copy(fresh = true)
          i += 1
        case "--user" =>
          options = options.copy(user = args(i + 1))
          i += 2
        case "--password" =>
          options = options.copy(password = args(i + 1))
          i += 2
        case "--root-password" =>
          options = options.copy(rootPassword = args(i + 1))
          i += 2
        case "--script" =>
          options = options.copy(script = Some(Path.of(args(i + 1))))
          i += 2
        case "--timeout" =>
          options = options.copy(timeout = Duration.ofSeconds(args(i + 1).toLongOption.getOrElse(120)))
          i += 2
        case "--boot-timeout" =>
          options = options.copy(bootTimeout = Duration.ofSeconds(args(i + 1).toLongOption.getOrElse(60)))
          i += 2
        case "--accel" =>
          options = options.copy(accel = AccelMode.parse(args(i + 1)).getOrElse(AccelMode.HVF))
          i += 2
        case "--log" =>
          options = options.copy(logFile = Some(Path.of(args(i + 1))))
          i += 2
        case "--keep" =>
          options = options.copy(keepDisk = true)
          i += 1
        case "--verbose" | "-v" =>
          options = options.copy(verbose = true)
          i += 1
        case _ =>
          return (options, args.drop(i))
    (options, Seq.empty)
