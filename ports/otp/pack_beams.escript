#!/usr/bin/env escript
%% Packs a command's compiled modules into a KOS .beams file, as
%% ports/otp/elixir_cmd.exs does for Elixir (ports/otp/gleam_cmd.sh runs
%% this for Gleam):
%%
%%   escript ports/otp/pack_beams.escript OUT CMD_EBIN [DEP_EBIN...]
%%
%% CMD_EBIN holds the command's own modules, one of which must export
%% main/1; the DEP_EBINs hold its libraries' (Gleam's stdlib). OUT gets
%% the command's modules and every library module they reach (by name, in
%% their atom tables, which covers both calls and module names passed
%% around), as an Erlang term: [{module, beam}], which /otp/lib/kos_cmd
%% loads on KOS.
-mode(compile).

main([Out, CmdEbin | DepEbins]) ->
    %% (Not gleam's own <project>@@main, its `gleam run` entry point.)
    Own = maps:filter(fun(M, _) -> string:find(atom_to_list(M), "@@") =:= nomatch end, beams(CmdEbin)),
    All = maps:merge(maps:from_list(lists:append([maps:to_list(beams(D)) || D <- DepEbins])), Own),
    [clash(M) || M <- maps:keys(Own)],
    case [M || {M, B} <- maps:to_list(Own), exports_main(B)] of
        [_] -> ok;
        [] -> fail("no module has `pub fn main(args: List(String))`");
        Ms -> fail(io_lib:format("more than one module has main/1: ~p", [Ms]))
    end,
    Used = reach(maps:keys(Own), All, #{}),
    ok = file:write_file(Out, term_to_binary([{M, maps:get(M, All)} || M <- lists:sort(maps:keys(Used))]));
main(_) ->
    fail("usage: pack_beams.escript OUT CMD_EBIN [DEP_EBIN...]").

beams(Dir) ->
    maps:from_list([{list_to_atom(filename:basename(F, ".beam")), element(2, file:read_file(F))}
                    || F <- filelib:wildcard(filename:join(Dir, "*.beam"))]).

exports_main(Beam) ->
    {ok, {_, [{exports, Exports}]}} = beam_lib:chunks(Beam, [exports]),
    lists:member({main, 1}, Exports).

%% A Gleam file's module is named after it (lib.gleam is `lib`), so one
%% named like an Erlang module would replace it on KOS.
clash(M) ->
    case code:which(M) of
        non_existing -> ok;
        _ -> fail(io_lib:format("module ~p has the name of an Erlang/OTP module: rename its file", [M]))
    end.

reach([], _, Seen) -> Seen;
reach([M | Rest], All, Seen) when is_map_key(M, Seen) -> reach(Rest, All, Seen);
reach([M | Rest], All, Seen) ->
    case All of
        #{M := Beam} ->
            {ok, {_, [{atoms, Atoms}]}} = beam_lib:chunks(Beam, [atoms]),
            reach([A || {_, A} <- Atoms, is_map_key(A, All)] ++ Rest, All, Seen#{M => true});
        _ ->
            reach(Rest, All, Seen)
    end.

fail(Why) ->
    io:format(standard_error, "~ts~n", [Why]),
    halt(1).
