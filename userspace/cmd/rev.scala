import scala.io.StdIn
import java.nio.file.Files
import java.nio.file.Path
import scala.jdk.CollectionConverters.*

@main def rev(args: String*): Unit =
  args.length match
    case 0 =>
      Iterator.continually(StdIn.readLine())
        .takeWhile(_ != null)
        .foreach { line =>
          println(line.reverse)
        }
    case _ =>
      for arg <- args do
        Files.readAllLines(Path.of(arg)).asScala
          .foreach { line =>
            println(line.reverse)
          }
