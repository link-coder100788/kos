import java.nio.file.Files
import java.nio.file.Path

object StringsExtractor:
  private def isPrintable(b: Int): Boolean =
    (b >= 32 && b <= 126) || b == 9

  def extract(file: String, minLength: Int = 4): LazyList[String] =
    val stream = Files.newInputStream(Path.of(file))
    val byteIter = Iterator.continually(stream.read())
      .takeWhile(_ != -1)
    new Iterator[String]:
      private val buf = new StringBuilder
      override def hasNext: Boolean =
        while byteIter.hasNext do
          val b = byteIter.next()
          if isPrintable(b) then
            buf.append(b.toChar)
          else if buf.length >= minLength then
            return true
          else
            buf.clear()
        if buf.length >= minLength then true
        else
          stream.close()
          false
      override def next(): String =
        val result = buf.toString()
        buf.clear()
        result
    .to(LazyList)

@main def strings(file: String, minLength: Int = 4): Unit =
  StringsExtractor.extract(file, minLength).foreach(println)
