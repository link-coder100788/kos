import java.nio.file.{Files, Path}
import java.util.Base64

object B64Coder:
  def encode(from: String, to: String): Unit =
    val bytes = Files.readAllBytes(Path.of(from))
    val encoded = Base64.getEncoder.encodeToString(bytes)
    val _ = Files.writeString(Path.of(to), encoded)

  def decode(from: String, to: String): Unit =
    val contents = Files.readString(Path.of(from))
    val decoded = Base64.getDecoder.decode(contents)
    val _ = Files.write(Path.of(to), decoded)


@main def b64(mode: String, from: String, to: String): Unit =
  mode match
    case "encode" => B64Coder.encode(from, to)
    case "decode" => B64Coder.decode(from, to)
    case _ => println("b64: invalid usage encode|decode <input path> <output path>")
