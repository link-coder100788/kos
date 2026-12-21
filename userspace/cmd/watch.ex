defmodule Watch do
  def main(args) do
    case args do
      [cmd, "-n", delay | rest] ->
        case Float.parse(delay) do
          {d, ""} when d > 0 -> watch(cmd, rest, d)
          _ -> usage()
        end

      [cmd | rest] ->
        watch(cmd, rest, 1)

      _ ->
        usage()
    end
  end

  def watch(cmd, arg, delay) when is_number(delay) do
    System.cmd(cmd, arg, into: IO.stream())
    :timer.sleep(round(delay * 1000))
    watch(cmd, arg, delay)
  end

  def usage do
    IO.puts("watch: invalid usage: watch <cmd> [-n delay (s)] <args>")
    System.halt(1)
  end
end
