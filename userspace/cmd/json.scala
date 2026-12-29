// json [-c] [-i N] [file]: reads JSON from the file (or stdin), checks it,
// and writes it again laid out: indented by N spaces (2 unless -i says),
// or with -c all on one line. A mistake is reported with its line and
// column, and the exit status is 1. Written in Scala: make disk builds it
// into /bin/json.jar, which KOS runs on its JVM with Scala's library from
// /.kos/lib/scala (make openjdk).
import scala.io.Source
import scala.util.{Try, Using}

enum JValue:
  case Null
  case Bool(value: Boolean)
  case Num(text: String)
  case Str(value: String)
  case Arr(items: Vector[JValue])
  case Obj(fields: Vector[(String, JValue)])

final class JsonError(message: String, val line: Int, val column: Int) extends Exception(message)

/** A recursive-descent parser over the whole text. */
final class Parser(text: String):
  private var at = 0

  private def fail(what: String): Nothing =
    val before = text.substring(0, at.min(text.length))
    val line = before.count(_ == '\n') + 1
    val column = at - (before.lastIndexOf('\n') + 1) + 1
    throw JsonError(what, line, column)

  private def peek: Char = if at < text.length then text(at) else '\u0000'

  private def skipSpace(): Unit =
    while at < text.length && " \t\r\n".contains(text(at)) do at += 1

  private def expect(word: String): Unit =
    if text.startsWith(word, at) then at += word.length
    else fail(s"expected $word")

  def document(): JValue =
    val value = this.value()
    skipSpace()
    if at < text.length then fail("more after the end of the value")
    value

  private def value(): JValue =
    skipSpace()
    peek match
      case '{' => obj()
      case '[' => arr()
      case '"' => JValue.Str(string())
      case 't' => expect("true"); JValue.Bool(true)
      case 'f' => expect("false"); JValue.Bool(false)
      case 'n' => expect("null"); JValue.Null
      case c if c == '-' || c.isDigit => number()
      case '\u0000' => fail("unexpected end")
      case c => fail(s"unexpected '$c'")

  private def obj(): JValue =
    at += 1
    val fields = Vector.newBuilder[(String, JValue)]
    skipSpace()
    if peek == '}' then
      at += 1
      return JValue.Obj(Vector.empty)
    var more = true
    while more do
      skipSpace()
      if peek != '"' then fail("expected a name in quotes")
      val name = string()
      skipSpace()
      expect(":")
      fields += name -> value()
      skipSpace()
      peek match
        case ',' => at += 1
        case '}' => at += 1; more = false
        case _ => fail("expected , or }")
    JValue.Obj(fields.result())

  private def arr(): JValue =
    at += 1
    val items = Vector.newBuilder[JValue]
    skipSpace()
    if peek == ']' then
      at += 1
      return JValue.Arr(Vector.empty)
    var more = true
    while more do
      items += value()
      skipSpace()
      peek match
        case ',' => at += 1
        case ']' => at += 1; more = false
        case _ => fail("expected , or ]")
    JValue.Arr(items.result())

  private def string(): String =
    at += 1
    val out = StringBuilder()
    while peek != '"' do
      peek match
        case '\u0000' => fail("unterminated string")
        case '\\' =>
          at += 1
          peek match
            case '"' => out += '"'
            case '\\' => out += '\\'
            case '/' => out += '/'
            case 'b' => out += '\b'
            case 'f' => out += '\f'
            case 'n' => out += '\n'
            case 'r' => out += '\r'
            case 't' => out += '\t'
            case 'u' =>
              val hex = text.slice(at + 1, at + 5)
              if hex.length < 4 || !hex.forall(c => c.isDigit || "abcdefABCDEF".contains(c)) then fail("bad \\u escape")
              out += Integer.parseInt(hex, 16).toChar
              at += 4
            case c => fail(s"bad escape \\$c")
          at += 1
        case c if c < ' ' => fail("control character in a string")
        case c =>
          out += c
          at += 1
    at += 1
    out.toString

  private def number(): JValue =
    val start = at
    if peek == '-' then at += 1
    if !peek.isDigit then fail("bad number")
    while peek.isDigit do at += 1
    if peek == '.' then
      at += 1
      if !peek.isDigit then fail("bad number")
      while peek.isDigit do at += 1
    if peek == 'e' || peek == 'E' then
      at += 1
      if peek == '+' || peek == '-' then at += 1
      if !peek.isDigit then fail("bad number")
      while peek.isDigit do at += 1
    JValue.Num(text.substring(start, at))

def quote(s: String): String =
  val out = StringBuilder("\"")
  for c <- s do
    c match
      case '"' => out ++= "\\\""
      case '\\' => out ++= "\\\\"
      case '\n' => out ++= "\\n"
      case '\r' => out ++= "\\r"
      case '\t' => out ++= "\\t"
      case c if c < ' ' => out ++= f"\\u${c.toInt}%04x"
      case c => out += c
  out += '"'
  out.toString

/** `value` as text: on one line if indent is 0, else laid out. */
def render(value: JValue, indent: Int, depth: Int = 0): String =
  val pad = " " * (indent * (depth + 1))
  val end = " " * (indent * depth)
  val (open, close, sep) = if indent == 0 then ("", "", ",") else ("\n", "\n", ",\n")
  value match
    case JValue.Null => "null"
    case JValue.Bool(b) => b.toString
    case JValue.Num(n) => n
    case JValue.Str(s) => quote(s)
    case JValue.Arr(items) if items.isEmpty => "[]"
    case JValue.Obj(fields) if fields.isEmpty => "{}"
    case JValue.Arr(items) =>
      items.map(v => pad + render(v, indent, depth + 1)).mkString("[" + open, sep, close + end + "]")
    case JValue.Obj(fields) =>
      val colon = if indent == 0 then ":" else ": "
      fields.map((k, v) => pad + quote(k) + colon + render(v, indent, depth + 1))
        .mkString("{" + open, sep, close + end + "}")

@main def json(args: String*): Unit =
  var indent = 2
  var file: Option[String] = None
  var rest = args.toList
  def usage(): Nothing =
    System.err.println("usage: json [-c] [-i N] [file]")
    sys.exit(2)
  while rest.nonEmpty do
    rest match
      case "-c" :: tail => indent = 0; rest = tail
      case "-i" :: n :: tail if n.toIntOption.exists(i => i >= 0 && i <= 16) => indent = n.toInt; rest = tail
      case opt :: _ if opt.startsWith("-") && opt.length > 1 => usage()
      case name :: tail if file.isEmpty => file = Some(name); rest = tail
      case _ => usage()
  val name = file.getOrElse("stdin")
  val text = file match
    case Some(f) =>
      Using(Source.fromFile(f, "UTF-8"))(_.mkString).getOrElse {
        System.err.println(s"json: $f: no such file")
        sys.exit(1)
      }
    case None => Source.stdin.mkString
  try
    val value = Parser(text).document()
    println(render(value, indent))
  catch
    case e: JsonError =>
      System.err.println(s"json: $name:${e.line}:${e.column}: ${e.getMessage}")
      sys.exit(1)
