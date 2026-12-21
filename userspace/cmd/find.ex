defmodule Find do
  def main(path) do
    find(path)
    |> Enum.each(&IO.puts/1)
  end

  def find(path) do
    case File.ls(path) do
      {:ok, entries} ->
        entries
        |> Enum.map(&Path.join(path, &1))
        |> Enum.flat_map(fn entry ->
          if File.dir?(entry) do
            [entry | find(entry)]
          else
            [entry]
          end
        end)
        |> then(&[path | &1])

      {:error, reason} ->
        IO.puts("find: error: #{reason}")
        {:error, reason}
    end
  end
end
