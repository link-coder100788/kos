error id: file://<WORKSPACE>/userspace/cmd/kv.scala:[131,131) in virtfile:file://<WORKSPACE>/userspace/cmd/kv.scala(... ase class )
file://<WORKSPACE>/file:<WORKSPACE>/userspace/cmd/kv.scala
file://<WORKSPACE>/userspace/cmd/kv.scala:6: error: expected identifier; obtained eof


Current stack trace:
java.base/java.lang.Thread.getStackTrace(Thread.java:2219)
scala.meta.internal.mtags.ScalaToplevelMtags.failMessage(ScalaToplevelMtags.scala:1250)
scala.meta.internal.mtags.ScalaToplevelMtags.$anonfun$reportError$1(ScalaToplevelMtags.scala:1236)
scala.meta.internal.metals.StdReporter.$anonfun$create$1(ReportContext.scala:148)
scala.util.Try$.apply(Try.scala:256)
scala.meta.internal.metals.StdReporter.create(ReportContext.scala:143)
scala.meta.pc.reports.Reporter.create(Reporter.java:10)
scala.meta.internal.mtags.ScalaToplevelMtags.reportError(ScalaToplevelMtags.scala:1233)
scala.meta.internal.mtags.ScalaToplevelMtags.newIdentifier(ScalaToplevelMtags.scala:1107)
scala.meta.internal.mtags.ScalaToplevelMtags.emitMember(ScalaToplevelMtags.scala:788)
scala.meta.internal.mtags.ScalaToplevelMtags.loop(ScalaToplevelMtags.scala:263)
scala.meta.internal.mtags.ScalaToplevelMtags.indexRoot(ScalaToplevelMtags.scala:96)
scala.meta.internal.metals.SemanticdbDefinition$.foreachWithReturnMtags(SemanticdbDefinition.scala:83)
scala.meta.internal.metals.Indexer.indexSourceFile(Indexer.scala:562)
scala.meta.internal.metals.Indexer.$anonfun$reindexWorkspaceSources$3(Indexer.scala:693)
scala.meta.internal.metals.Indexer.$anonfun$reindexWorkspaceSources$3$adapted(Indexer.scala:690)
scala.collection.AbstractIterator.foreach(Iterator.scala:1386)
scala.meta.internal.metals.Indexer.reindexWorkspaceSources(Indexer.scala:690)
scala.meta.internal.metals.MetalsLspService.$anonfun$onChange$2(MetalsLspService.scala:951)
scala.runtime.java8.JFunction0$mcV$sp.apply(JFunction0$mcV$sp.scala:20)
scala.concurrent.Future$.apply$$anonfun$1(Future.scala:725)
scala.concurrent.impl.Promise$Transformation.run(Promise.scala:529)
java.base/java.util.concurrent.ThreadPoolExecutor.runWorker(ThreadPoolExecutor.java:1090)
java.base/java.util.concurrent.ThreadPoolExecutor$Worker.run(ThreadPoolExecutor.java:614)
java.base/java.lang.Thread.run(Thread.java:1527)

  case class 
             ^
#### Short summary: 

expected identifier; obtained eof