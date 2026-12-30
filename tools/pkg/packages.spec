# Which files go in which package (see tools/pkg/src/spec.rs). Each file
# goes in the first package with a pattern matching it, and every file
# make lays out for the disk must be in one. `required yes`: every system
# has it, so pkg upgrade installs it when it's new and pkg remove won't
# remove it without -f. A version is the one here plus a hash of the
# package's contents.

package libc
version 1.0
description The C library (libc.dylib) and the dynamic linker (ld.so)
required yes
files .kos/lib/ld.so .kos/lib/libc.dylib

package zlib
version 1.3.1
description zlib, the compression library (libz.dylib), and its headers
depends libc
required yes
files .kos/lib/libz.dylib .kos/include/zlib.h .kos/include/zconf.h

package libc++
version 21.1.8
description C++'s runtime: libc++, libc++abi and libunwind (LLVM's)
depends libc
required yes
files .kos/lib/libc++.dylib .kos/lib/libc++abi.dylib .kos/lib/libunwind.dylib

package libffi
version 3.8.3
description libffi: calling C functions chosen at run time, and closures
depends libc
files .kos/lib/libffi.dylib .kos/include/ffi.h .kos/include/ffitarget.h

package capstone
version 5.0.9
description Capstone, the disassembler library (AArch64), its headers, and disasm
depends libc
files .kos/lib/libcapstone.dylib .kos/include/capstone/** bin/disasm.elf.b64

package pkg
version 1.0
description The package manager, its sources and trusted keys
depends libc zlib
required yes
files bin/pkg.elf.b64 .kos/pkg/**
conffiles .kos/pkg/sources

package sh
version 0.5.12
description dash, the POSIX shell, as /bin/sh
depends libc
required yes
files bin/sh.elf.b64

package lua
version 5.4.7
description Lua, the scripting language
depends libc
files bin/lua.elf.b64

package tcc
version 0.9.28
description TinyCC, the C compiler, with the C library's headers
depends libc
files bin/tcc.elf.b64 .kos/include/** .kos/lib/tcc/**

package erlang
version 29.2
description Erlang/OTP and Elixir: erl, elixir and iex
files bin/erl.elf bin/elixir.elf bin/iex.elf otp/**

package openjdk
version 27.0.1.1
description OpenJDK 27: java (with the C1 and C2 JITs) and javac
files bin/java.elf bin/javac.elf jdk/**

package jvm-commands
version 1.0
description Commands written in Java, Kotlin and Scala (sort, uniq, json), and Kotlin's and Scala's libraries
depends openjdk
files bin/*.jar .kos/lib/kotlin/** .kos/lib/scala/**

package beam-commands
version 1.0
description Commands written in Elixir and Gleam (find, top, watch...)
depends erlang
files bin/*.beams

package base
version 1.0
description The system commands in /bin (ls, cat, grep, ssh, sshd, edit...)
depends libc sh
required yes
files bin/*.elf.b64

package ca-certificates
version 1.0
description The root certificates HTTPS trusts
required yes
files .kos/certs/**

package fonts
version 2.37
description The desktop's fonts: DejaVu Sans, Sans Mono and Serif (add your own .ttf or .otf to /.kos/fonts)
required yes
files .kos/fonts/**

package kai
version 1.0
description K-AI's model and Paint's digit reader
required yes
files kai/** digits/**

package demos
version 1.0
description Example programs, in the Programs window
depends libc
files programs/**

package games
version 1.0
description Games, in /games
depends libc
files games/**

package samples
version 1.0
description Sample files: K programs, images, sounds
files k/** images/** sounds/** files/**
