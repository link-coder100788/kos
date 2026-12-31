import java.time.LocalDateTime
import java.time.ZoneId
import java.util.concurrent.Executors
import java.time.temporal.ChronoUnit
import java.nio.file.attribute.FileTime
import java.util.concurrent.TimeUnit
import java.nio.file.Path
import java.nio.file.Files
import scala.jdk.CollectionConverters.*
import scala.sys.process.*
import scala.util.control.NonFatal

case class CronExpression(
  minutes: Set[Int],
  hours: Set[Int],
  daysOfMonth: Set[Int],
  months: Set[Int],
  daysOfWeek: Set[Int],
  domWildcard: Boolean,
  dowWildcard: Boolean,
):
  def matches(dt: LocalDateTime): Boolean =
    val minOk = minutes.contains(dt.getMinute())
    val hrOk = hours.contains(dt.getHour())
    val monthOk = months.contains(dt.getMonthValue())
    val cronDow  = dt.getDayOfWeek.getValue() % 7
    val domMatch = daysOfMonth.contains(dt.getDayOfMonth)
    val dowMatch = daysOfWeek.contains(cronDow)
    val dayOk =
      if domWildcard && dowWildcard then true
      else if domWildcard then dowMatch
      else if dowWildcard then domMatch
      else domMatch || dowMatch
    minOk && hrOk && monthOk && dayOk

object CronExpression:
  def parse(expr: String): Either[String, CronExpression] =
    val parts = expr.trim().split("\\s+")
    if parts.length != 5 then Left(s"Expected 5 fields, got ${parts.length}")
    else
      for
        mins  <- parseField(parts(0), 0, 59)
        hrs   <- parseField(parts(1), 0, 23)
        dom   <- parseField(parts(2), 1, 31)
        mon   <- parseField(parts(3), 1, 12)
        dow   <- parseField(parts(4), 0, 7).map(_.map(d => if d == 7 then 0 else d))
      yield CronExpression(mins, hrs, dom, mon, dow, parts(2) == "*", parts(4) == "*")

  private def parseField(field: String, min: Int, max: Int): Either[String, Set[Int]] =
    val results = field.split(",").toList.map { part =>
      val stepSplit = part.split("/")
      if stepSplit.length > 2 then Left(s"Invalid step syntax: $part")
      else
        val step = if stepSplit.length == 2 then stepSplit(1).toIntOption.getOrElse(-1) else 1
        if step <= 0 then Left(s"Invalid step value in: $part")
        else
          val base =
            if stepSplit.length == 2 && !stepSplit(0).contains("-") && stepSplit(0) != "*"
            then parseRange(stepSplit(0), min, max).map(r => r.start to max)
            else parseRange(stepSplit(0), min, max)
          base.map(range => (range.start to range.end by step).toSet)
    }
    results.foldLeft[Either[String, Set[Int]]](Right(Set.empty)) {
      case (Right(acc), Right(set)) => Right(acc ++ set)
      case (Left(err), _)           => Left(err)
      case (_, Left(err))           => Left(err)
    }

  private def parseRange(token: String, min: Int, max: Int): Either[String, Range.Inclusive] =
    if token == "*" then Right(min to max)
    else if token.contains("-") then
      token.split("-").flatMap(_.toIntOption) match
        case Array(a, b) if a >= min && b <= max && a <= b => Right(a to b)
        case _ => Left(s"Invalid range: $token")
    else
      token.toIntOption match
        case Some(v) if v >= min && v <= max => Right(v to v)
        case _ => Left(s"Out of bounds ($min-$max): $token")

case class CronJob(expr: CronExpression, command: String)

object CrontabParser:
  def parse(path: Path): Either[String, Vector[CronJob]] =
    if !Files.exists(path) then Left(s"Crontab file not found: $path")
    else
      val lines = Files.readAllLines(path).asScala.toVector
      lines.zipWithIndex.foldLeft[Either[String, Vector[CronJob]]](Right(Vector.empty)) {
        case (Left(err), _) => Left(err)
        case (Right(acc), (rawline, idx)) =>
          val line = rawline.trim()
          if line.isEmpty() || line.startsWith("#") then Right(acc)
          else
            val tokens = line.split("\\s+", 6)
            if tokens.length < 6 then
              Left(s"Line ${idx + 1}: expected 5 schedule fields + command, got '$line'")
            else
              val schedule = tokens.take(5).mkString(" ")
              val command  = tokens(5).trim
              CronExpression.parse(schedule) match
                case Left(err) => Left(s"Line ${idx + 1} ($schedule): $err")
                case Right(expr) => Right(acc :+ CronJob(expr, command))
      }

class CronScheduler(crontabPath: Path, zone: ZoneId = ZoneId.systemDefault()):
  private val ticker = Executors.newSingleThreadScheduledExecutor()
  private val workers = Executors.newCachedThreadPool()
  @volatile private var jobs: Vector[CronJob] = Vector.empty
  private var lastMinute: LocalDateTime = LocalDateTime.now(zone).truncatedTo(ChronoUnit.MINUTES)
  private var lastModified: Option[FileTime] = None
  private var watch = true

  private val MaxCatchUpMinutes = 60L

  def reload(): Unit =
    CrontabParser.parse(crontabPath) match
      case Right(newJobs) =>
        jobs = newJobs
        println(s"[${LocalDateTime.now(zone)}] Loaded ${newJobs.size} job(s) from $crontabPath")
      case Left(err) =>
        Console.err.println(s"[${LocalDateTime.now(zone)}] Crontab reload error (keeping previous jobs): $err")

  private def modifiedTime(): Option[FileTime] =
    try Some(Files.getLastModifiedTime(crontabPath))
    catch case _: java.io.IOException => None

  private def reloadIfChanged(): Unit =
    val mtime = modifiedTime()
    if mtime.isDefined && mtime != lastModified then
      lastModified = mtime
      reload()

  def start(watchFile: Boolean = true): Unit =
    watch = watchFile
    lastModified = modifiedTime()
    reload()
    scheduleNextTick()

  private def scheduleNextTick(): Unit =
    if !ticker.isShutdown then
      val now = LocalDateTime.now(zone)
      val next = now.truncatedTo(ChronoUnit.MINUTES).plusMinutes(1)
      val delayMs = math.max(1L, ChronoUnit.MILLIS.between(now, next))
      try ticker.schedule((() => tick()): Runnable, delayMs, TimeUnit.MILLISECONDS)
      catch case _: java.util.concurrent.RejectedExecutionException => ()

  private def tick(): Unit =
    try
      if watch then reloadIfChanged()
      val now = LocalDateTime.now(zone).truncatedTo(ChronoUnit.MINUTES)
      if now.isAfter(lastMinute) then
        val gap = ChronoUnit.MINUTES.between(lastMinute, now)
        var minute = if gap > MaxCatchUpMinutes then now else lastMinute.plusMinutes(1)
        while !minute.isAfter(now) do
          runDue(minute)
          minute = minute.plusMinutes(1)
        lastMinute = now
    catch
      case NonFatal(e) =>
        Console.err.println(s"[${LocalDateTime.now(zone)}] cron tick failed: $e")
    finally
      scheduleNextTick()

  private def runDue(minute: LocalDateTime): Unit =
    jobs.foreach { job =>
      if job.expr.matches(minute) then
        workers.submit((() => runCommand(job.command)): Runnable)
    }

  private def runCommand(cmd: String): Unit =
    try
      val code = Seq("/bin/sh", "-c", cmd).!
      if code != 0 then Console.err.println(s"$cmd failed: exit code $code")
    catch
      case NonFatal(e) => Console.err.println(s"$cmd failed to start: $e")

  def stop(): Unit =
    ticker.shutdownNow()
    workers.shutdown()

@main def cron(args: String*): Unit =
  val path = Path.of(args.headOption.getOrElse("/.kos/kos.crontab"))
  val daemon = CronScheduler(path)
  sys.addShutdownHook(daemon.stop())
  daemon.start(watchFile = true)
  Thread.currentThread().join()
