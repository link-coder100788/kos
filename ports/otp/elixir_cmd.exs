# Builds a KOS command from Elixir sources (make disk runs this for each
# userspace/cmd/<name>.ex, or a folder's .ex files, on this computer):
#
#   elixir ports/otp/elixir_cmd.exs OUT SOURCE...
#
# compiles them and writes every module they define, as BEAM bytecode, to
# OUT (<name>.beams), as an Erlang term: [{module, beam}]. One module must
# have main/1. On KOS, /otp/lib/kos_cmd (ports/otp/kos_cmd.erl) loads them
# and calls it. This computer's Elixir must be built for the same OTP
# release as KOS's Erlang, as the .beam files make otp copies are.

[out | sources] = System.argv()

tmp = Path.join(System.tmp_dir!(), "kos_cmd_#{System.unique_integer([:positive])}")
File.mkdir_p!(tmp)

try do
  modules =
    case Kernel.ParallelCompiler.compile_to_path(sources, tmp, return_diagnostics: true) do
      {:ok, modules, _} -> modules
      {:error, _, _} -> System.halt(1)
    end

  beams =
    for module <- modules do
      {module, File.read!(Path.join(tmp, "#{module}.beam"))}
    end

  has_main = fn {_, beam} ->
    {:ok, {_, [exports: exports]}} = :beam_lib.chunks(beam, [:exports])
    {:main, 1} in exports
  end

  case Enum.count(beams, has_main) do
    1 ->
      File.write!(out, :erlang.term_to_binary(beams))

    0 ->
      IO.puts(:stderr, "#{Enum.join(sources, " ")}: no module defines main/1")
      System.halt(1)

    _ ->
      IO.puts(:stderr, "#{Enum.join(sources, " ")}: more than one module defines main/1")
      System.halt(1)
  end
after
  File.rm_rf!(tmp)
end
