defmodule Top do
  def main(args) do
    case args do
      [delay | rest] ->
        case Float.parse(delay) do
          {d, ""} -> run(delay, rest)
          _ -> usage()
        end

      _ ->
        usage()
    end
  end

  def run(delay, args) when is_number(delay) do
    IO.puts(pfetch(args))
    :timer.sleep(round(delay))
    run(delay, args)
  end

  def pfetch(args) do
    {out, 0} = System.cmd("ps", args)
    out
  end

  def usage do
    IO.puts("top: usage: top <delay> [args?]")
    System.halt(1)
  end
end
