package dev.noahpegna.kosexec

import java.io.InputStream
import java.io.OutputStream
import java.time.Duration
import java.nio.charset.StandardCharsets
import java.io.InputStreamReader
import java.io.IOException
import java.nio.file.Path
import java.io.Writer
import java.nio.file.Files

enum ConsoleError(message: String) extends Exception(message):
  case Timeout(waitingFor: Seq[String], tail: String)
    extends ConsoleError(s"timed out waiting for ${waitingFor.map(w => s"\"$w\"").mkString(" or ")}; last output:\n$tail")
  case QemuExited(tail: String)
    extends ConsoleError(s"QEMU exited; last output:\n$tail")
  case KernelPanic(lines: Seq[String])
    extends ConsoleError("kernel panic")
  case LoginRefused(user: String)
    extends ConsoleError(s"KOS didn't accept the password for $user")

class SerialConsole(in: InputStream, out: OutputStream, transcript: Option[Path], echo: Boolean):
  import SerialConsole.PanicMarker

  private val lock = Object()
  private val all = StringBuilder()
  private var consumed = 0
  private var eof = false
  private var panicAt = -1
  private var lastOutput = System.nanoTime
  private val log: Option[Writer] = transcript.map(Files.newBufferedWriter(_, StandardCharsets.UTF_8))

  def expect(wanted: String, timeout: Duration): Unit =
    expectAny(Seq(wanted), timeout)

  def expectAny(wanted: Seq[String], timeout: Duration): String =
    val deadline = System.nanoTime() + timeout.toNanos()
    lock.synchronized {
      var hit: Option[(Int, String)] = None
      while hit.isEmpty do
        if panicAt >= 0 then throw panic()
        val found = wanted.map(w => (all.indexOf(w, consumed), w)).filter(_._1 >= 0)
        if found.nonEmpty then hit = Some(found.minBy(_._1))
        else
          if eof then throw ConsoleError.QemuExited(tail)
          val left = deadline - System.nanoTime
          if left <= 0 then throw ConsoleError.Timeout(wanted, tail)
          lock.wait(math.max(1, left / 1_000_000))
      val (at, w) = hit.get
      consumed = at + w.length
      w
    }

  def send(line: String): Unit =
    out.write((line + "\r").getBytes(StandardCharsets.UTF_8))
    out.flush()

  def login(user: String, password: String, bootTimeout: Duration): Unit =
    expect("login: ", bootTimeout)
    send(user)
    expect("password: ", Duration.ofSeconds(10))
    send(password)
    val prompt = if user == "root" then "# " else "> "
    if expectAny(Seq(prompt, "login: "), Duration.ofSeconds(60)) == "login: " then
      throw ConsoleError.LoginRefused(user)

  private def panic(): ConsoleError =
    while !eof && System.nanoTime - lastOutput < 2_000_000_000L do lock.wait(200)
    ConsoleError.KernelPanic(all.substring(panicAt).linesIterator.toSeq)

  private def tail: String = all.toString.takeRight(500)

  private def readLoop(): Unit =
    val chars = InputStreamReader(in, StandardCharsets.UTF_8)
    val buf = new Array[Char](4096)
    try
      var n = chars.read(buf)
      while n != -1 do
        val text = String(buf, 0, n).replace("\r", "")
        log.foreach { w => w.write(text); w.flush() }
        if echo then { System.err.print(text); System.err.flush() }
        lock.synchronized {
          val from = math.max(0, all.length - PanicMarker.length)
          all.append(text)
          if panicAt < 0 then panicAt = all.indexOf(PanicMarker, from)
          lastOutput = System.nanoTime
          lock.notifyAll()
        }
        n = chars.read(buf)
    catch case _: IOException => ()
    finally
      lock.synchronized { eof = true; lock.notifyAll() }
      log.foreach(_.close())

  private val reader = Thread(() => readLoop(), "kos-serial")
  reader.setDaemon(true)
  reader.start()

object SerialConsole:
  val PanicMarker = "Kernel Panic!"
