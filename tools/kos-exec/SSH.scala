package dev.noahpegna.kosexec

import java.io.InputStream
import java.io.OutputStream
import java.time.Duration
import net.schmizz.sshj.SSHClient
import net.schmizz.sshj.transport.verification.PromiscuousVerifier
import net.schmizz.sshj.userauth.UserAuthException

object SSH:
  def run(port: Int, user: String, password: String, command: String, stdin: InputStream,
    connectFor: Duration = Duration.ofSeconds(10)): Either[String, Int] =
      connect(port, connectFor).flatMap { ssh =>
        try
          ssh.authPassword(user, password)
          val session = ssh.startSession()
          try
            val cmd = session.exec(command)
            val out = pump(cmd.getInputStream, System.out, closeAfter = false)
            val err = pump(cmd.getErrorStream, System.err, closeAfter = false)
            pump(stdin, cmd.getOutputStream, closeAfter = true)
            cmd.join()
            out.join()
            err.join()
            Option(cmd.getExitStatus) match
              case Some(status) => Right(status.intValue)
              case None => Left(s"the command ended without an exit status (signal ${cmd.getExitSignal})")
          finally session.close()
        catch
          case _: UserAuthException => Left(s"KOS didn't accept the password for $user over ssh")
          case e: Exception => Left(s"ssh: ${e.getMessage}")
        finally ssh.disconnect()
      }

  private def connect(port: Int, limit: Duration): Either[String, SSHClient] =
    val deadline = System.nanoTime + limit.toNanos
    var last = ""
    while System.nanoTime < deadline do
      val ssh = SSHClient()
      ssh.addHostKeyVerifier(PromiscuousVerifier())
      ssh.setConnectTimeout(2000)
      try
        ssh.connect("127.0.0.1", port)
        return Right(ssh)
      catch case e: Exception =>
        last = Option(e.getMessage).getOrElse(e.getClass.getSimpleName)
        try ssh.close() catch case _: Exception => ()
        Thread.sleep(200)
    Left(s"couldn't reach sshd on port $port: $last")

  private def pump(in: InputStream, out: OutputStream, closeAfter: Boolean): Thread =
    val t = Thread(() => {
      val buf = new Array[Byte](8192)
      try
        var n = in.read(buf)
        while n != -1 do
          out.write(buf, 0, n)
          out.flush()
          n = in.read(buf)
      catch case _: java.io.IOException => ()
      finally if closeAfter then try out.close() catch case _: java.io.IOException => ()
    })
    t.setDaemon(true)
    t.start()
    t
