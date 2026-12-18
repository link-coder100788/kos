# freq [file]...: how often each word appears in the files (or stdin),
# most common first, then alphabetically: "count<TAB>word" lines. Words are
# runs of letters (any script), compared in lower case.
#
# A command written in Elixir: `make disk` compiles it to BEAM bytecode,
# /bin/freq.beams, which KOS runs on Erlang (see ports/otp/KOS.md).
defmodule Freq do
  def main(files) do
    case read(files) do
      {:ok, text} ->
        Regex.scan(~r/\p{L}+/u, String.downcase(text))
        |> List.flatten()
        |> Enum.frequencies()
        |> Enum.sort_by(fn {word, count} -> {-count, word} end)
        |> Enum.each(fn {word, count} -> IO.puts("#{count}\t#{word}") end)

        0

      {:error, file, reason} ->
        IO.puts(:stderr, "freq: #{file}: #{:file.format_error(reason)}")
        1
    end
  end

  defp read([]), do: {:ok, IO.read(:stdio, :eof)}

  defp read(files) do
    Enum.reduce_while(files, {:ok, ""}, fn file, {:ok, acc} ->
      case File.read(file) do
        {:ok, text} -> {:cont, {:ok, acc <> text <> "\n"}}
        {:error, reason} -> {:halt, {:error, file, reason}}
      end
    end)
  end
end
