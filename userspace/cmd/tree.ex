defmodule TreeOptions do
  defstruct max_depth: 64,
            all: false,
            dirs_only: false,
            show_size: false,
            full_path: false

  def parse(args) do
    {parsed, positional_args, invalid} =
      OptionParser.parse(args,
        strict: [
          max_depth: :integer,
          all: :boolean,
          dirs_only: :boolean,
          show_size: :boolean,
          full_path: :boolean
        ],
        aliases: [
          L: :max_depth,
          a: :all,
          d: :dirs_only,
          s: :show_size,
          f: :full_path
        ]
      )

    options = struct(__MODULE__, parsed)
    paths = if positional_args == [], do: ["."], else: positional_args
    {options, paths, invalid}
  end
end

defmodule Tree do
  def main(args) do
    {options, paths, invalid} = TreeOptions.parse(args)

    if invalid != [] do
      bad_flags = Enum.map_join(invalid, " ", fn {flag, _} -> flag end)
      IO.puts("tree: warn: invalid arguments were passed: #{bad_flags}")
    end

    Enum.each(paths, fn path ->
      IO.puts(if options.full_path, do: Path.expand(path), else: path)
      walk(path, "", options.max_depth, options)
    end)
  end

  def walk(_path, _prefix, depth, _options) when depth <= 0, do: :ok

  def walk(path, prefix, depth, options) do
    items = entries(path, options)
    total = length(items)

    items
    |> Enum.with_index()
    |> Enum.each(fn {{name, full_path}, index} ->
      last? = index == total - 1
      branch = if last?, do: "`-- ", else: "|-- "

      label = if options.full_path, do: Path.expand(full_path), else: name

      label =
        if options.show_size do
          case File.stat(full_path) do
            {:ok, stat} -> "#{label} (#{stat.size} bytes)"
            {:error, _} -> label
          end
        else
          label
        end

      IO.puts("#{prefix}#{branch}#{label}")

      if File.dir?(full_path) do
        child_prefix = prefix <> if(last?, do: "    ", else: "│   ")
        walk(full_path, child_prefix, depth - 1, options)
      end
    end)
  end

  def entries(path, options) do
    case File.ls(path) do
      {:ok, entries} ->
        entries
        |> Enum.sort()
        |> Enum.reject(fn entry -> not options.all and String.starts_with?(entry, ".") end)
        |> Enum.map(fn entry -> {entry, Path.join(path, entry)} end)
        |> Enum.filter(fn {_entry, full_path} ->
          not options.dirs_only or File.dir?(full_path)
        end)

      {:error, reason} ->
        IO.puts("tree: error: #{path}: #{:file.format_error(reason)}")
        []
    end
  end
end
