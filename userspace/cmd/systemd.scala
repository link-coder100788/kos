import java.nio.file.{Files, Path, Paths}
import java.util.concurrent.{ConcurrentHashMap, Executors, TimeUnit}
import scala.jdk.CollectionConverters.*
import scala.sys.process.*
import scala.util.control.NonFatal

class Runner(file: Path):
  private val procs = new ConcurrentHashMap[String, Process]()
  private val supervised = ConcurrentHashMap.newKeySet[String]()
  private val pool = Executors.newCachedThreadPool()
  @volatile private var desiredCommands = Set.empty[String]

  private val MinBackoffMs = 3000L
  private val MaxBackoffMs = 60000L
  private val HealthyRunMs = 30000L

  def sync(): Unit =
    try
      if !Files.exists(file) then return
      desiredCommands = Files.readAllLines(file).asScala
        .map(_.trim).filter(l => l.nonEmpty && !l.startsWith("#")).toSet
      procs.keySet().asScala.diff(desiredCommands).foreach { cmd =>
        Option(procs.remove(cmd)).foreach { p =>
          p.destroy()
          println(s"Stopped: $cmd")
        }
      }
      desiredCommands.foreach(ensureRunning)
    catch
      case NonFatal(e) => Console.err.println(s"sync failed: $e")

  private def wanted(cmd: String): Boolean =
    desiredCommands.contains(cmd) && !pool.isShutdown

  private def ensureRunning(cmd: String): Unit =
    if wanted(cmd) && supervised.add(cmd) then
      try pool.submit((() => supervise(cmd)): Runnable)
      catch case e: java.util.concurrent.RejectedExecutionException => supervised.remove(cmd)

  private def supervise(cmd: String): Unit =
    var backoff = MinBackoffMs
    try
      while wanted(cmd) do
        try
          println(s"Starting: $cmd")
          val started = System.currentTimeMillis()
          val p = Seq("/bin/sh", "-c", cmd).run()
          procs.put(cmd, p)
          if !wanted(cmd) then
            procs.remove(cmd, p)
            p.destroy()
          val code = p.exitValue()
          procs.remove(cmd, p)
          if System.currentTimeMillis() - started >= HealthyRunMs then backoff = MinBackoffMs
          if wanted(cmd) then
            println(s"Exited ($code), restarting in ${backoff / 1000}s: $cmd")
            Thread.sleep(backoff)
            backoff = math.min(backoff * 2, MaxBackoffMs)
        catch
          case _: InterruptedException => return
          case NonFatal(e) =>
            if wanted(cmd) then
              println(s"Error (${e.getMessage}), retrying in ${backoff / 1000}s: $cmd")
              Thread.sleep(backoff)
              backoff = math.min(backoff * 2, MaxBackoffMs)
    catch
      case _: InterruptedException => ()
    finally
      supervised.remove(cmd)
      if wanted(cmd) then ensureRunning(cmd)

  def stopAll(): Unit =
    desiredCommands = Set.empty
    pool.shutdownNow()
    procs.values().asScala.foreach(_.destroy())

@main def runServices(args: String*): Unit =
  val runner = Runner(Paths.get(args.headOption.getOrElse("/.kos/services.txt")))
  sys.addShutdownHook(runner.stopAll())
  val loop = Executors.newSingleThreadScheduledExecutor()
  loop.scheduleAtFixedRate(() => runner.sync(), 0, 5, TimeUnit.SECONDS)
  Thread.currentThread().join()
