import java.nio.file.Files
import java.nio.file.Path

object HexDumper:
  def format(bytes: Array[Byte], bytesPerLine: Int = 16): String =
    bytes
      .grouped(bytesPerLine)
      .zipWithIndex
      .map { case (chunk, lineIdx) =>
        val offset = f"${lineIdx * bytesPerLine}%08x"
        val hexPart = chunk
          .map(b => f"${b & 0xff}%02x")
          .padTo(bytesPerLine, "  ")
          .grouped(8)
          .map(_.mkString(" "))
          .mkString("  ")
          val asciiPart = chunk
            .map(b => if b >= 32 && b <= 126 then b.toChar else ".")
            .mkString
          s"$offset  $hexPart  |$asciiPart|"
      }
      .mkString("\n")

@main def hexdump(path: String, rest: Int*): Unit =
  val bytesPerLine = rest.headOption.getOrElse(16)
  val data = Files.readAllBytes(Path.of(path))
  println(HexDumper.format(data, bytesPerLine))
