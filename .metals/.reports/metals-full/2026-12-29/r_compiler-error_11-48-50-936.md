error id: 8F45996719A782419025150D6B92CB66
file://<WORKSPACE>/userspace/cmd/kv.scala
### java.lang.IllegalAccessError: class scala.meta.internal.mtags.JavacMtags (in unnamed module @0x543295b0) cannot access class com.sun.tools.javac.util.Context (in module jdk.compiler) because module jdk.compiler does not export com.sun.tools.javac.util to unnamed module @0x543295b0

occurred in the presentation compiler.



action parameters:
offset: 1258
uri: file://<WORKSPACE>/userspace/cmd/kv.scala
text:
```scala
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

  def@@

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
	dotty.tools.pc.completions.OverrideCompletions$.toCompletionValue(OverrideCompletions.scala:434)
	dotty.tools.pc.completions.OverrideCompletions$.contribute$$anonfun$1(OverrideCompletions.scala:125)
	scala.collection.immutable.List.map(List.scala:248)
	dotty.tools.pc.completions.OverrideCompletions$.contribute(OverrideCompletions.scala:113)
	dotty.tools.pc.completions.Completions.advancedCompletions(Completions.scala:517)
	dotty.tools.pc.completions.Completions.completions(Completions.scala:169)
	dotty.tools.pc.completions.CompletionProvider.completions(CompletionProvider.scala:144)
	dotty.tools.pc.ScalaPresentationCompiler.complete$$anonfun$1(ScalaPresentationCompiler.scala:217)
	scala.meta.internal.pc.CompilerAccess.withSharedCompiler(CompilerAccess.scala:149)
	scala.meta.internal.pc.CompilerAccess.$anonfun$1(CompilerAccess.scala:93)
	scala.meta.internal.pc.CompilerAccess.onCompilerJobQueue$$anonfun$1(CompilerAccess.scala:210)
	scala.meta.internal.pc.CompilerJobQueue$Job.run(CompilerJobQueue.scala:153)
	java.base/java.util.concurrent.ThreadPoolExecutor.runWorker(ThreadPoolExecutor.java:1090)
	java.base/java.util.concurrent.ThreadPoolExecutor$Worker.run(ThreadPoolExecutor.java:614)
	java.base/java.lang.Thread.run(Thread.java:1527)
```
#### Short summary: 

java.lang.IllegalAccessError: class scala.meta.internal.mtags.JavacMtags (in unnamed module @0x543295b0) cannot access class com.sun.tools.javac.util.Context (in module jdk.compiler) because module jdk.compiler does not export com.sun.tools.javac.util to unnamed module @0x543295b0