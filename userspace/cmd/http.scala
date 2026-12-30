import java.net.http.HttpRequest
import java.net.URI
import java.net.http.HttpRequest.BodyPublishers
import java.net.http.HttpClient
import java.net.http.HttpResponse.BodyHandlers
import scala.jdk.CollectionConverters.*

def escape(s: String): String =
  s.replace("\\", "\\\\").replace("\"", "\\\"")

@main def http(args: String*): Unit =
  if args.length < 2 then
    System.err.println("http: usage: http <METHOD> <URL> [Header:Value ...] [key=value ...]")
    sys.exit(1)
  val method = args(0).toUpperCase()
  val rawUrl = args(1)
  val url = if rawUrl.startsWith("http") then rawUrl else s"https://$rawUrl"
  val (headers, fields) = args.drop(2).foldLeft((Map.empty[String, String], Map.empty[String, String])) {
    case ((hdrs, flds), arg) if arg.contains("=") && !arg.startsWith(":") =>
      val Array(k, v) = arg.split("=", 2)
      (hdrs, flds + (k -> v))
    case ((hdrs, flds), arg) if arg.contains(":") =>
      val Array(k, v) = arg.split(":", 2)
      (hdrs + (k.trim -> v.trim), flds)
    case (acc, _) => acc
  }
  val jsonBody =
    if fields.isEmpty then ""
    else fields.map((k, v) => s""""${escape(k)}":"${escape(v)}"""").mkString("{", ",", "}")
  val reqBuilder = HttpRequest.newBuilder().uri(URI.create(url))
  if fields.nonEmpty then reqBuilder.header("Content-Type", "application/json")
  headers.foreach((k, v) => reqBuilder.header(k, v))
  val publisher = if jsonBody.isEmpty then BodyPublishers.noBody() else BodyPublishers.ofString(jsonBody)
  reqBuilder.method(method, publisher)
  val client = HttpClient.newBuilder().followRedirects(HttpClient.Redirect.NORMAL).build()
  val response = client.send(reqBuilder.build(), BodyHandlers.ofString())
  println(s"HTTP/${response.version()} ${response.statusCode()}")
  response.headers().map().asScala.foreach { (k, vals) =>
    println(s"$k: ${vals.asScala.mkString(", ")}")
  }
  println()
  println(response.body())
