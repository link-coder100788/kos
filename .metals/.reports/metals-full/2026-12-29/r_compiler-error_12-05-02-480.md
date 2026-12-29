error id: FA5B961AFB7C8C1E6FC7FF890A6AC2AF
file://<WORKSPACE>/userspace/cmd/kv.scala
### java.lang.IllegalAccessError: class scala.meta.internal.mtags.JavacMtags (in unnamed module @0x543295b0) cannot access class com.sun.tools.javac.util.Context (in module jdk.compiler) because module jdk.compiler does not export com.sun.tools.javac.util to unnamed module @0x543295b0

occurred in the presentation compiler.



action parameters:
offset: 6919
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
            val tokens = line.trim.split@@("\\s+").toList.filter(_.nonEmpty)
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
  val now = Instant.start()
  KvStore.run(args)
  

```


presentation compiler configuration:
Scala version: 3.10.1-bin-nonbootstrapped
Classpath:
<HOME>/Library/Caches/Coursier/v1/https/repo1.maven.org/maven2/org/scala-lang/scala3-library_3/3.10.1/scala3-library_3-3.10.1.jar [exists ], <HOME>/Library/Caches/Coursier/v1/https/repo1.maven.org/maven2/org/scala-lang/scala-library/3.10.1/scala-library-3.10.1.jar [exists ]
Options:





#### Error stacktrace:

```
scala.meta.internal.mtags.JavacMtags.indexRoot(JavacMtags.scala:126)
	scala.meta.internal.mtags.MtagsIndexer.index(MtagsIndexer.scala:22)
	scala.meta.internal.mtags.MtagsIndexer.index$(MtagsIndexer.scala:21)
	scala.meta.internal.mtags.JavacMtags.index(JavacMtags.scala:106)
	scala.meta.internal.mtags.Mtags.index(Mtags.scala:106)
	scala.meta.internal.mtags.Mtags.allSymbols(Mtags.scala:21)
	scala.meta.internal.mtags.SymbolIndexBucket.allSymbols(SymbolIndexBucket.scala:293)
	scala.meta.internal.mtags.SymbolIndexBucket.addMtagsSourceFile(SymbolIndexBucket.scala:304)
	scala.meta.internal.mtags.SymbolIndexBucket.$anonfun$query0$4(SymbolIndexBucket.scala:224)
	scala.meta.internal.mtags.SymbolIndexBucket.$anonfun$query0$4$adapted(SymbolIndexBucket.scala:224)
	scala.collection.immutable.List.foreach(List.scala:331)
	scala.meta.internal.mtags.SymbolIndexBucket.$anonfun$query0$3(SymbolIndexBucket.scala:224)
	scala.meta.internal.mtags.SymbolIndexBucket.$anonfun$query0$3$adapted(SymbolIndexBucket.scala:224)
	scala.Option.foreach(Option.scala:499)
	scala.meta.internal.mtags.SymbolIndexBucket.query0(SymbolIndexBucket.scala:224)
	scala.meta.internal.mtags.SymbolIndexBucket.query(SymbolIndexBucket.scala:193)
	scala.meta.internal.mtags.OnDemandSymbolIndex.$anonfun$findSymbolDefinition$1(OnDemandSymbolIndex.scala:143)
	scala.collection.immutable.List.flatMap(List.scala:291)
	scala.meta.internal.mtags.OnDemandSymbolIndex.findSymbolDefinition(OnDemandSymbolIndex.scala:143)
	scala.meta.internal.mtags.OnDemandSymbolIndex.definition(OnDemandSymbolIndex.scala:48)
	scala.meta.internal.metals.Docstrings.indexSymbol(Docstrings.scala:138)
	scala.meta.internal.metals.Docstrings.documentation(Docstrings.scala:49)
	scala.meta.internal.metals.MetalsSymbolSearch.documentation(MetalsSymbolSearch.scala:47)
	dotty.tools.pc.utils.InteractiveEnrichments$.symbolDocumentation(InteractiveEnrichments.scala:267)
	dotty.tools.pc.printer.ShortenedTypePrinter.paramsDocs$lzyINIT1$1(ShortenedTypePrinter.scala:312)
	dotty.tools.pc.printer.ShortenedTypePrinter.paramsDocs$1(ShortenedTypePrinter.scala:316)
	dotty.tools.pc.printer.ShortenedTypePrinter.$anonfun$3(ShortenedTypePrinter.scala:333)
	dotty.tools.pc.printer.ShortenedTypePrinter.paramLabel(ShortenedTypePrinter.scala:483)
	dotty.tools.pc.printer.ShortenedTypePrinter.$anonfun$2(ShortenedTypePrinter.scala:334)
	scala.collection.immutable.List.flatMap(List.scala:291)
	dotty.tools.pc.printer.ShortenedTypePrinter.label$1$$anonfun$1(ShortenedTypePrinter.scala:321)
	scala.collection.immutable.List.flatMap(List.scala:291)
	dotty.tools.pc.printer.ShortenedTypePrinter.label$1(ShortenedTypePrinter.scala:320)
	dotty.tools.pc.printer.ShortenedTypePrinter.defaultMethodSignature(ShortenedTypePrinter.scala:345)
	dotty.tools.pc.printer.ShortenedTypePrinter.hoverSymbol(ShortenedTypePrinter.scala:243)
	dotty.tools.pc.HoverProvider$.hoverSignature$1(HoverProvider.scala:86)
	dotty.tools.pc.HoverProvider$.hover(HoverProvider.scala:187)
	dotty.tools.pc.ScalaPresentationCompiler.hover$$anonfun$1(ScalaPresentationCompiler.scala:527)
	scala.meta.internal.pc.CompilerAccess.withSharedCompiler(CompilerAccess.scala:149)
	scala.meta.internal.pc.CompilerAccess.withNonInterruptableCompiler$$anonfun$1(CompilerAccess.scala:133)
	scala.meta.internal.pc.CompilerAccess.onCompilerJobQueue$$anonfun$1(CompilerAccess.scala:210)
	scala.meta.internal.pc.CompilerJobQueue$Job.run(CompilerJobQueue.scala:153)
	java.base/java.util.concurrent.ThreadPoolExecutor.runWorker(ThreadPoolExecutor.java:1090)
	java.base/java.util.concurrent.ThreadPoolExecutor$Worker.run(ThreadPoolExecutor.java:614)
	java.base/java.lang.Thread.run(Thread.java:1527)
```
#### Short summary: 

java.lang.IllegalAccessError: class scala.meta.internal.mtags.JavacMtags (in unnamed module @0x543295b0) cannot access class com.sun.tools.javac.util.Context (in module jdk.compiler) because module jdk.compiler does not export com.sun.tools.javac.util to unnamed module @0x543295b0