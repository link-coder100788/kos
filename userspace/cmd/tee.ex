defmodule Tee do
  def main(args) do
    case args do
      [path | _] ->
        content =
          IO.stream(:stdio, :line)
          |> Enum.reduce_while({"", 0}, fn line, {acc, empty_count} ->
            if String.trim(line) == "" do
              new_count = empty_count + 1
              new_acc = acc <> line

              if new_count >= 2 do
                {:halt, {new_acc, new_count}}
              else
                {:cont, {new_acc, new_count}}
              end
            else
              {:cont, {acc <> line, 0}}
            end
          end)
          |> elem(0)

        File.write(path, content)

      _ ->
        IO.puts(:stderr, "tee: invalid args: #{args}")
    end
  end
end
