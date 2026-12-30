import scala.io.StdIn
import java.nio.file.Files
import java.nio.file.Path
import scala.jdk.CollectionConverters.*

@main def tac(args: String*): Unit =
  args.length match
    case 0 =>
      Iterator.continually(StdIn.readLine())
        .takeWhile(_ != null)
        .toList
        .reverse
        .foreach(println)
    case _ =>
      for arg <- args do
        Files.readAllLines(Path.of(arg)).asScala
          .reverse
          .foreach(println)
