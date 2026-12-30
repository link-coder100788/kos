import java.nio.ByteBuffer
import java.nio.charset.StandardCharsets
import scala.util.Using
import java.net.DatagramSocket
import java.net.InetAddress
import java.net.DatagramPacket
import scala.util.Random
import java.nio.file.Files
import java.nio.file.Path
import scala.compiletime.ops.double
import scala.jdk.CollectionConverters.*
import java.io.IOException

case class DnsHeader(
  id: Short,
  flags: Short,
  qdCount: Short,
  anCount: Short = 0,
  nsCount: Short = 0,
  arCount: Short = 0,
)

case class DnsQuestion(
  qName: String,
  qType: Short,
  qClass: Short = 1,
)

case class DnsRequest(
  header: DnsHeader,
  questions: List[DnsQuestion]
):
  def toBytes: Array[Byte] =
    val buf = ByteBuffer.allocate(512)
    buf.putShort(header.id)
    buf.putShort(header.flags)
    buf.putShort(header.qdCount)
    buf.putShort(header.anCount)
    buf.putShort(header.nsCount)
    buf.putShort(header.arCount)
    questions.foreach { q =>
      q.qName.stripSuffix(".").split("\\.").foreach { label =>
        val bytes = label.getBytes(StandardCharsets.US_ASCII)
        buf.put(bytes.length.toByte)
        buf.put(bytes)
      }
      buf.put(0.toByte)
      buf.putShort(q.qType)
      buf.putShort(q.qClass)
    }
    val result = new Array[Byte](buf.position())
    buf.flip()
    buf.get(result)
    result

object DnsRequest:
  def query(id: Short, domain: String, qType: Short = 1): DnsRequest =
    DnsRequest(
      header = DnsHeader(
        id = id,
        flags = 0x0100.toShort,
        qdCount = 1,
      ),
      questions = List(DnsQuestion(qName = domain, qType = qType)),
    )

object DnsResolver:
  def send(payload: Array[Byte], serverIp: String): Array[Byte] =
    Using.resource(new DatagramSocket()) { socket =>
      socket.setSoTimeout(5000)
      val address = InetAddress.getByName(serverIp)
      val requestPacket = new DatagramPacket(payload, payload.length, address, 53)
      socket.send(requestPacket)
      val buffer = new Array[Byte](512)
      val responsePacket = new DatagramPacket(buffer, buffer.length)
      socket.receive(responsePacket)
      buffer.take(responsePacket.getLength())
    }

case class DnsRecord(
  name: String,
  recordType: Int,
  recordClass: Int,
  ttl: Long,
  data: String,
)

case class DnsResponse(
  id: Int,
  flags: Int,
  questions: Int,
  answers: List[DnsRecord],
  authorities: Int,
  additional: Int,
)

object DnsResponse:
  def parse(data: Array[Byte]): DnsResponse =
    val buf = ByteBuffer.wrap(data)
    val id = buf.getShort() & 0xffff
    val flags = buf.getShort() & 0xffff
    val qdCount = buf.getShort() & 0xffff
    val anCount = buf.getShort() & 0xffff
    val nsCount = buf.getShort() & 0xffff
    val arCount = buf.getShort() & 0xffff
    for _ <- 0 until qdCount do
      skipName(buf)
      buf.getShort()
      buf.getShort()
    val answers = (0 until anCount).map { _ =>
      val name = readName(data, buf.position())
      buf.position(name._2)
      val recordType = buf.getShort() & 0xffff
      val recordClass = buf.getShort() & 0xffff
      val ttl = buf.getInt() & 0xffffffffL
      val length = buf.getShort() & 0xffff
      val offset = buf.position()
      val bytes = new Array[Byte](length)
      buf.get(bytes)
      val value = recordType match
        case 1 if length == 4 =>
          InetAddress.getByAddress(bytes).getHostAddress()
        case 28 if length == 16 =>
          InetAddress.getByAddress(bytes).getHostAddress()
        case _ =>
          bytes.map(b => f"${b & 0xff}%02x").mkString

      DnsRecord(name._1, recordType, recordClass, ttl, value)
    }.toList
    DnsResponse(id, flags, qdCount, answers, nsCount, arCount)

  private def skipName(buf: ByteBuffer): Unit =
    var done = false
    while !done do
      val length = buf.get() & 0xff
      if length == 0 then done = true
      else if (length & 0xc0) == 0xc0 then
        buf.get()
        done = true
      else
        buf.position(buf.position() + length)

  private def readName(data: Array[Byte], start: Int): (String, Int) =
    val labels = scala.collection.mutable.ListBuffer[String]()
    var pos = start
    var nextPos = -1
    var done = false
    while !done do
      val length = data(pos) & 0xff
      if length == 0 then
        if nextPos == -1 then nextPos = pos + 1
        done = true
      else if (length & 0xc0) == 0xc0 then
        val pointer =
          ((length & 0x3f) << 8) | (data(pos + 1) & 0xff)
        if nextPos == -1 then nextPos = pos + 2
        pos = pointer
      else
        pos += 1
        labels += new String(data, pos, length, StandardCharsets.US_ASCII)
        pos += length
    (labels.mkString("."), nextPos)

def getKOSDns(): InetAddress =
  Files.readAllLines(Path.of("/.kos/resolv.conf")).asScala
    .map(_.strip)
    .collectFirst {
      case line if line.startsWith("nameserver") && line.split("\\s+").length >= 2 =>
        InetAddress.getByName(line.split("\\s+")(1))
    }
    .getOrElse(throw IOException("no DNS server (no network yet?)"))

@main def dig(server: String = "", domains: String*): Unit =
  val targetServer = if server.nonEmpty then server else getKOSDns().getHostAddress()
  for domain <- domains do
    val query = DnsRequest.query(Random().between(0, Short.MaxValue).toShort, domain)
    val response = DnsResolver.send(query.toBytes, targetServer)
    val parsed = DnsResponse.parse(response)
    println(s";; ANSWER SECTION: ${parsed.answers.length} records")
      parsed.answers.foreach { record =>
        println(s"${record.name} ${record.ttl} IN ${record.recordType} ${record.data}")
      }
