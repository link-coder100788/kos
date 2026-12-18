%% Runs a KOS command written in Elixir: a `<name>.beams` file in /bin,
%% made from userspace/cmd/<name>.ex by ports/otp/elixir_cmd.exs, which is
%% every module of the command, compiled, as an Erlang term:
%% [{Module, BeamBinary}].
%%
%% The kernel's loader runs a .beams file as
%%   /bin/elixir.elf --run-beams <file> <args>...
%% which starts Erlang with `-s kos_cmd main -extra <file> <args>...`.
%% This loads the modules, starts Elixir, and calls main/1 of the one
%% module that has it, with the arguments as Elixir strings. Its result is
%% the exit status if it's an integer (else 0); a crash prints the error
%% and exits with 1. System.halt/1 works as usual.
-module(kos_cmd).
-export([main/0]).

main() ->
    [File | Args] = init:get_plain_arguments(),
    Name = filename:basename(File, ".beams"),
    Status =
        try run(File, Args)
        catch
            throw:{kos_cmd, Why} ->
                io:format(standard_error, "~ts: ~ts~n", [Name, Why]),
                1;
            Class:Reason:Stack ->
                io:put_chars(standard_error, report(Class, Reason, Stack)),
                1
        end,
    erlang:halt(Status).

run(File, Args) ->
    Modules = load(File),
    {ok, _} = application:ensure_all_started(elixir),
    Main = main_module(Modules),
    case Main:main([unicode:characters_to_binary(A) || A <- Args]) of
        Status when is_integer(Status) -> Status;
        _ -> 0
    end.

%% Loads every module in the file, returning their names.
load(File) ->
    Bin = case file:read_file(File) of
        {ok, B} -> B;
        {error, Why} -> throw({kos_cmd, io_lib:format("can't read ~ts: ~p", [File, Why])})
    end,
    Modules = try binary_to_term(Bin) of
        L when is_list(L) -> L;
        _ -> throw({kos_cmd, "not a command made by elixir_cmd.exs"})
    catch
        error:badarg -> throw({kos_cmd, "not a command made by elixir_cmd.exs"})
    end,
    [begin {module, M} = code:load_binary(M, File, Beam), M end || {M, Beam} <- Modules].

main_module(Modules) ->
    case [M || M <- Modules, erlang:function_exported(M, main, 1)] of
        [Main] -> Main;
        [] -> throw({kos_cmd, "no module has main/1"});
        _ -> throw({kos_cmd, "more than one module has main/1"})
    end.

%% An error as Elixir would show it, if Elixir can.
report(Class, Reason, Stack) ->
    try
        ['Elixir.Exception':format(Class, Reason, Stack), $\n]
    catch
        _:_ -> io_lib:format("** ~p: ~p~n~p~n", [Class, Reason, Stack])
    end.
