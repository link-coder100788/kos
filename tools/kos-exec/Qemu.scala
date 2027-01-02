package dev.noahpegna.kosexec

import java.nio.file.Path
import java.nio.file.Files
import java.util.concurrent.atomic.AtomicBoolean
import java.net.ServerSocket
import scala.util.Try
import java.util.Comparator
import java.util.concurrent.TimeUnit

class Qemu(val dir: Path, val process: Process, keep: Boolean) extends AutoCloseable:
  private val closed = AtomicBoolean(false)

  def close(): Unit =
    if closed.compareAndSet(false, true) then
      Qemu.stop(process)
      if keep then System.err.println(s"kos-exec: kept $dir")
      else Qemu.deleteRecursively(dir)

  def closeOnExit(): this.type =
    Runtime.getRuntime().addShutdownHook(Thread(() => close()))
    this

object Qemu:
  def scratchDir(root: Path): Path =
    Files.createDirectories(root)
    Files.createTempDirectory(root, "run-")

  def copyDisk(from: Path, into: Path): Either[String, Path] =
    if !Files.isRegularFile(from) then Left(s"$from: no such file")
    else
      val dest = into.resolve("disk.img")
      Try(Files.copy(from, dest)).toEither
        .left.map(e => s"copying $from: ${e.getMessage}")
        .map(_ => dest)

  def freePort(): Int =
    val socket = ServerSocket(0)
    try socket.getLocalPort() finally socket.close()

  def repoRoot(): Either[String, Path] =
    run(Seq("git", "rev-parse", "--show-toplevel"), Path.of("."))
      .left.map(_ => "not inside the KOS repository")
      .map(out => Path.of(out.trim))

  def commandLine(repo: Path, disk: Path, port: Int, accel: AccelMode): Either[String, Seq[String]] =
    if !Files.isRegularFile(repo.resolve("build/kos.bin")) then Left("build/kos.bin is missing: run make kos")
    else
      val accelName = accel match
        case AccelMode.TCG => "tcg"
        case AccelMode.HVF => "hvf"
      val make = Seq(
        "make", "-s", "qemu-args",
        s"DISK=${disk.toAbsolutePath}",
        s"ACCEL=$accelName",
        "AUDIO=none",
        s"FWD=tcp:127.0.0.1:$port-:22",
      )
      run(make, repo).map { out =>
        out.trim.split("\\s+").toSeq ++
          Seq("-display", "none", "-serial", "stdio", "-monitor", "none")
      }

  def start(cmd: Seq[String], dir: Path, keep: Boolean, inheritIO: Boolean = false): Either[String, Qemu] =
    val pb = ProcessBuilder(cmd*)
    if inheritIO then pb.inheritIO()
    else pb.redirectError(dir.resolve("qemu.log").toFile)
    Try(pb.start()).toEither match
      case Right(p) => Right(Qemu(dir, p, keep))
      case Left(e) =>
        if !keep then deleteRecursively(dir)
        Left(s"starting QEMU: ${e.getMessage}")

  def stop(p: Process): Unit =
    if p.isAlive then
      p.destroy()
      if !p.waitFor(3, TimeUnit.SECONDS) then
        p.destroyForcibly()
        p.waitFor()

  def deleteRecursively(dir: Path): Unit =
    if Files.exists(dir) then
      val paths = Files.walk(dir)
      try paths.sorted(Comparator.reverseOrder[Path]()).forEach(Files.delete)
      finally paths.close()

  private def run(cmd: Seq[String], cwd: Path): Either[String, String] =
    Try {
      val p = ProcessBuilder(cmd*)
        .directory(cwd.toFile)
        .redirectError(ProcessBuilder.Redirect.INHERIT)
        .start()
      val out = String(p.getInputStream.readAllBytes())
      (p.waitFor(), out)
    }.toEither match
      case Right((0, out)) => Right(out)
      case Right((code, _)) => Left(s"${cmd.mkString(" ")} exited with $code")
      case Left(e) => Left(s"${cmd.mkString(" ")}: ${e.getMessage}")
