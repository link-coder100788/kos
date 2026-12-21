//! kc, the K compiler: K source -> [lexer] -> [parser] (AST) ->
//! [typecheck] -> [ir] -> [aarch64_codegen] (via [encoder]) -> [kbin].
//!
//! `no_std` + `alloc`. The kernel drives it from the shell (`shell::kc`)
//! and loads the KBIN images it makes (`loader::kbin`).

#![no_std]

extern crate alloc;

pub mod ast;
pub mod lexer;
pub mod parser;
pub mod typecheck;
pub mod ir;
pub mod encoder;
pub mod aarch64_codegen;
pub mod kbin;
#[cfg(feature = "test")]
pub mod test;
