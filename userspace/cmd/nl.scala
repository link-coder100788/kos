import scala.io.StdIn
import java.nio.file.Files
import java.nio.file.Path
import scala.jdk.CollectionConverters.*

@main def nl(args: String*): Unit =
  val numberedPrint = (item: (String, Int)) =>
    println(s"${item(1) + 1}  ${item(0)}")
  args.length match
    case 0 =>
      Iterator.continually(StdIn.readLine())
        .takeWhile(_ != null)
        .zipWithIndex
        .foreach(numberedPrint)
    case _ =>
      for arg <- args do
        Files.readAllLines(Path.of(arg)).asScala
          .zipWithIndex
          .foreach(numberedPrint)
