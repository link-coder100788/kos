error id: file://<WORKSPACE>/userspace/cmd/kv.scala:toMillis.
file://<WORKSPACE>/userspace/cmd/kv.scala
empty definition using pc, found symbol in pc: 
empty definition using semanticdb
empty definition using fallback
non-local guesses:
	 -scala/Predef.
	 -scala/Predef#
	 -scala/Predef().
offset: 7525
uri: file://<WORKSPACE>/userspace/cmd/kv.scala
text:
```scala
import java.nio.ByteBuffer
import java.nio.channels.FileChannel
import java.nio.charset.StandardCharsets
import java.nio.file.{Files, Path, StandardCopyOption, StandardOpenOption}
import scala.annotation.tailrec
import scala.io.StdIn
import scala.util.Using
import java.time.Instant
import java.time.Duration

object KvStore:
  private val FlagLive: Byte = 1
  private val FlagTombstone: Byte = 2
  private val HeaderSize = 17

  case class KeyEntry(offset: Long, valueSize: Int, timestamp: Long)

  enum Command:
    case Put(key: String, value: String)
    case Get(key: String)
    case Delete(key: String)
    case Keys(prefix: Option[String])
    case Compact
    case Stats
    case Help
    case Exit

  def parseCommand(tokens: List[String]): Either[String, Command] =
    tokens match
      case "put" :: k :: v :: Nil => Right(Command.Put(k, v))
      case "put" :: k :: rest if rest.nonEmpty => Right(Command.Put(k, rest.mkString(" ")))
      case "get" :: k :: Nil => Right(Command.Get(k))
      case "del" :: k :: Nil => Right(Command.Delete(k))
      case "keys" :: Nil => Right(Command.Keys(None))
      case "keys" :: prefix :: Nil => Right(Command.Keys(Some(prefix)))
      case "compact" :: Nil => Right(Command.Compact)
      case "stats" :: Nil => Right(Command.Stats)
      case ("help" | ".help") :: Nil => Right(Command.Help)
      case ("exit" | "quit" | ".exit") :: Nil => Right(Command.Exit)
      case Nil => Left("")
      case _ => Left("Unknown syntax. Commands: put <k> <v>, get <k>, del <k>, keys [prefix], compact, stats, exit")

  def loadIndex(channel: FileChannel): Map[String, KeyEntry] =
    val fileSize = channel.size()
    val headerBuf = ByteBuffer.allocate(HeaderSize)

    @tailrec
    def scan(pos: Long, acc: Map[String, KeyEntry]): Map[String, KeyEntry] =
      if pos + HeaderSize > fileSize then acc
      else
        headerBuf.clear()
        channel.read(headerBuf, pos)
        headerBuf.flip()
        val flag = headerBuf.get()
        val ts = headerBuf.getLong()
        val kSize = headerBuf.getInt()
        val vSize = headerBuf.getInt()
        val valOffset = pos + HeaderSize + kSize
        val nextPos = valOffset + vSize
        if nextPos > fileSize then acc
        else
          val keyBuf = ByteBuffer.allocate(kSize)
          channel.read(keyBuf, pos + HeaderSize)
          val key = String(keyBuf.array(), StandardCharsets.UTF_8)
          val updated =
            if flag == FlagLive then acc.updated(key, KeyEntry(valOffset, vSize, ts))
            else acc.removed(key)
          scan(nextPos, updated)
    scan(0L, Map.empty)

  def writeRecord(channel: FileChannel, flag: Byte, key: String, value: String): KeyEntry =
    val kBytes = key.getBytes(StandardCharsets.UTF_8)
    val vBytes = value.getBytes(StandardCharsets.UTF_8)
    val ts = System.currentTimeMillis()
    val totalSize = HeaderSize + kBytes.length + vBytes.length
    val buf = ByteBuffer.allocate(totalSize)
    buf.put(flag)
    buf.putLong(ts)
    buf.putInt(kBytes.length)
    buf.putInt(vBytes.length)
    buf.put(kBytes)
    buf.put(vBytes)
    buf.flip()
    val startPos = channel.size()
    channel.position(startPos)
    while buf.hasRemaining do channel.write(buf)
    channel.force(false)
    KeyEntry(startPos + HeaderSize + kBytes.length, vBytes.length, ts)

  def readValue(channel: FileChannel, entry: KeyEntry): String =
    val buf = ByteBuffer.allocate(entry.valueSize)
    channel.read(buf, entry.offset)
    String(buf.array(), StandardCharsets.UTF_8)

  def compact(dbPath: Path, currentChannel: FileChannel, index: Map[String, KeyEntry]): (FileChannel, Map[String, KeyEntry]) =
    val tmpPath = dbPath.resolveSibling(s"${dbPath.getFileName}.tmp")
    val newChannel = FileChannel.open(
      tmpPath,
      StandardOpenOption.CREATE,
      StandardOpenOption.WRITE,
      StandardOpenOption.READ,
      StandardOpenOption.TRUNCATE_EXISTING
    )
    val newIndex = index.foldLeft(Map.empty[String, KeyEntry]) { case (acc, (key, entry)) =>
      val value = readValue(currentChannel, entry)
      val newEntry = writeRecord(newChannel, FlagLive, key, value)
      acc.updated(key, newEntry)
    }
    currentChannel.close()
    Files.move(tmpPath, dbPath, StandardCopyOption.REPLACE_EXISTING)
    (newChannel, newIndex)

  def execute(cmd: Command, dbPath: Path, channel: FileChannel, index: Map[String, KeyEntry]): (Boolean, FileChannel, Map[String, KeyEntry]) =
    cmd match
      case Command.Put(k, v) =>
        val entry = writeRecord(channel, FlagLive, k, v)
        println("OK")
        (true, channel, index.updated(k, entry))
      case Command.Get(k) =>
        index.get(k) match
          case Some(entry) => println(readValue(channel, entry))
          case None => println("(nil)")
        (true, channel, index)
      case Command.Delete(k) =>
        if index.contains(k) then
          writeRecord(channel, FlagTombstone, k, "")
          println("OK")
          (true, channel, index.removed(k))
        else
          println("(nil)")
          (true, channel, index)
      case Command.Keys(prefixOpt) =>
        val matches = index.keys.toList.sorted.filter(k => prefixOpt.forall(k.startsWith))
        if matches.isEmpty then println("(empty)")
        else matches.foreach(println)
        (true, channel, index)
      case Command.Stats =>
        println(s"Live keys : ${index.size}")
        println(s"Disk bytes: ${channel.size()}")
        (true, channel, index)
      case Command.Compact =>
        val oldSize = channel.size()
        val (newCh, newIdx) = compact(dbPath, channel, index)
        println(s"Compacted: $oldSize -> ${newCh.size()} bytes")
        (true, newCh, newIdx)
      case Command.Help =>
        println("Commands: put <key> <val> | get <key> | del <key> | keys [prefix] | compact | stats | exit")
        (true, channel, index)
      case Command.Exit =>
        (false, channel, index)

  def run(args: String*): Unit =
    if args.isEmpty then
      System.err.println("Usage: kv <db-file> [command args...]")
      sys.exit(1)
    val dbPath = Path.of(args.head)
    var channel = FileChannel.open(
      dbPath,
      StandardOpenOption.CREATE,
      StandardOpenOption.READ,
      StandardOpenOption.WRITE
    )
    try
      var index = loadIndex(channel)
      val inlineCmd = args.tail.toList
      if inlineCmd.nonEmpty then
        parseCommand(inlineCmd) match
          case Right(cmd) =>
            val (_, ch, _) = execute(cmd, dbPath, channel, index)
            channel = ch
          case Left(err) =>
            System.err.println(err)
            sys.exit(1)
      else
        println(s"KOS KV Store (${dbPath.getFileName}) - ${index.size} keys loaded. Type 'help' or 'exit'.")
        var running = true
        while running do
          print("kv> ")
          val line = StdIn.readLine()
          if line == null then running = false
          else
            val tokens = line.trim.split("\\s+").toList.filter(_.nonEmpty)
            parseCommand(tokens) match
              case Right(cmd) =>
                val (keepGoing, ch, newIdx) = execute(cmd, dbPath, channel, index)
                running = keepGoing
                channel = ch
                index = newIdx
              case Left(err) if err.nonEmpty => println(err)
              case Left(_) => ()
    finally
      if channel.isOpen then channel.close()

@main def kv(args: String*): Unit =
  val now = Instant.now()
  KvStore.run(args)
  val elapsed = Duration.between(start, Instant.now()).toMil@@lis() / 1000.0
  println(s"kv: finished after $elapsed seconds")

```


#### Short summary: 

empty definition using pc, found symbol in pc: 