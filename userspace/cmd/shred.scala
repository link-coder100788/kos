import java.nio.file.Files
import java.nio.file.Path
import java.security.SecureRandom
import java.nio.channels.FileChannel
import java.nio.file.StandardOpenOption
import java.nio.ByteBuffer

object Shredder:
  def shredFile(file: String, passes: Int = 5): Unit =
    require(passes > 0, "Passes must be positive")
    val path = Path.of(file)
    val size = Files.size(path)
    val rand = new SecureRandom()
    val buffer = new Array[Byte](8192)
    val channel = FileChannel.open(
      path,
      StandardOpenOption.WRITE
    )
    try
      for _ <- 0 until passes do
        channel.position(0)
        var remaining = size
        while remaining > 0 do
          val count = math.min(buffer.length, remaining.toInt)
          rand.nextBytes(buffer)
          channel.write(ByteBuffer.wrap(buffer, 0, count))
          remaining -= count
        channel.force(true)
    finally
      channel.close()


@main def shred(args: String*): Unit =
  args.length match
    case 0 =>
      Console.err.println("invalid number of arguments")
    case _ =>
      for file <- args do Shredder.shredFile(file)
