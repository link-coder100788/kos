package dev.noahpegna.kosexec

import java.nio.file.Files
import java.nio.file.Path
import scala.util.Using
import java.util.concurrent.TimeUnit
import java.time.Duration

val WorkingDirectoryRoot: Path = Path.of("/private/tmp/kos-exec/")
val MetadataFile: String = "/private/tmp/kos-exec/.metadata.txt"

def updateMetadata(): Unit =
  val path = Path.of(MetadataFile)
  Option(path.getParent()).foreach(Files.createDirectories(_))
  val currentCount =
    if Files.exists(path) then Files.readString(path).trim.toIntOption.getOrElse(0)
    else 0
  Files.writeString(path, (currentCount + 1).toString())

def run(options: Options, command: Seq[String]): Int =
  val started = System.nanoTime()
  val booted =
    for
      repo <- Qemu.repoRoot()
      disk = resolveDisk(repo, options.disk)
      _ <- Either.cond(Files.isRegularFile(disk), (), s"$disk: no such file")
      port = Qemu.freePort()
      qemu <- boot(repo, disk, port, options)
    yield (qemu, port)
  booted match
    case Left(err) =>
      System.err.println(s"kos-exec: $err")
      125
    case Right((qemu, port)) =>
      startWatchdog(options.timeout)
      Using.resource(qemu.closeOnExit()) { q =>
        val console = SerialConsole(q.process.getInputStream, q.process.getOutputStream, transcript = options.logFile, echo = options.verbose)
        try
          console.login("root", options.rootPassword, options.bootTimeout)
          note(options, s"logged in as root after ${millisSince(started)} ms")
          console.send("bg sshd")
          console.expect("# ", Duration.ofSeconds(10))
          val (remote, stdin) = options.script match
            case Some(file) => ("sh -s", Files.newInputStream(file))
            case None       => (command.mkString(" "), System.in)
          val status = SSH.run(port, options.user, options.password, remote, stdin) match
            case Right(s) => s
            case Left(err) =>
              System.err.println(s"kos-exec: $err")
              125
          console.send("poweroff")
          if !q.process.waitFor(5, TimeUnit.SECONDS) then System.err.println("kos-exec: KOS didn't power off; stopping QEMU")
          status
        catch
          case ConsoleError.KernelPanic(lines) =>
            lines.foreach(System.err.println)
            126
          case e: ConsoleError.Timeout =>
            System.err.println(s"kos-exec: ${e.getMessage}")
            124
          case e: ConsoleError =>
            System.err.println(s"kos-exec: ${e.getMessage}")
            125
      }

def boot(repo: Path, disk: Path, port: Int, options: Options): Either[String, Qemu] =
  val dir = Qemu.scratchDir(WorkingDirectoryRoot)
  val started =
    for
      copy <- Qemu.copyDisk(disk, dir)
      cmd <- Qemu.commandLine(repo, copy, port, options.accel)
      qemu <- Qemu.start(cmd, dir, options.keepDisk)
    yield qemu
  if started.isLeft && !options.keepDisk then Qemu.deleteRecursively(dir)
  started

def resolveDisk(repo: Path, disk: Path): Path =
  if disk.isAbsolute || Files.exists(disk) then disk
  else repo.resolve(disk)

def startWatchdog(limit: Duration): Unit =
  val t = Thread(() => {
    Thread.sleep(limit.toMillis)
    System.err.println(s"kos-exec: timed out after ${limit.toSeconds} s")
    sys.exit(124)
    ()
  })
  t.setDaemon(true)
  t.start()

def note(options: Options, msg: String): Unit =
  if options.verbose then System.err.println(s"kos-exec: $msg")

def millisSince(t: Long): Long = (System.nanoTime - t) / 1_000_000

@main def main(args: String*): Unit =
  updateMetadata()
  val (options, command) = Options.parse(args*)
  val problem =
    if options.script.isEmpty && command.isEmpty then Some("needs a command or --script")
    else if options.script.nonEmpty && command.nonEmpty then Some("give a command or --script, not both")
    else if options.fresh then Some("--fresh isn't written yet")
    else None
  problem match
    case Some(p) =>
      System.err.println(s"kos-exec: $p")
      sys.exit(125)
    case None =>
      sys.exit(run(options, command))
