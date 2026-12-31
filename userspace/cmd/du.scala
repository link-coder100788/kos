import java.nio.file.Files
import java.nio.file.Path
import scala.util.Using
import scala.jdk.StreamConverters.*

object DiskUsageCalculator:
  def ofDirectory(path: String, depth: Int = 4): Long =
    def loop(current: Path, currentDepth: Int): Long =
      if currentDepth < 0 || !Files.exists(current) then 0L
      else if Files.isRegularFile(current) then Files.size(current)
      else if Files.isDirectory(current) && currentDepth > 0 then
        Using(Files.list(current)) { stream =>
          stream.toScala(LazyList)
            .map(child => loop(child, currentDepth - 1))
            .sum
        }.getOrElse(0L)
      else 0L
    loop(Path.of(path), depth)

  def humanReadable(bytes: Long): String =
    val units = Seq("B", "KiB", "MiB", "GiB", "TiB", "PiB")
    var size = bytes.toDouble
    var unit = 0
    while size >= 1024 && unit < units.length - 1 do
      size /= 1024
      unit += 1
    if unit == 0 then s"$bytes B"
    else f"$size%.2f ${units(unit)}"

@main def du(args: String*): Unit =
  args.length match
    case 0 => println("du: usage: du [file(s)]")
    case _ =>
      val human = if args.contains("-h") then true else false
      val paths = args.filterNot(_ == "-h")
      val values = for path <- paths yield (path, DiskUsageCalculator.ofDirectory(path))
      values.foreach { value =>
        val (dir, size) = value
        if human then println(s"$dir: ${DiskUsageCalculator.humanReadable(size)}")
        else println(s"$dir: $size")
      }
