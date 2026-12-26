# Contributing

Report bugs and suggest changes as issues on GitHub. For a bug, a short program or a test that shows it helps the most.

For a pull request:

- Add a test that fails without the change, if it changes what the library does.
- Run the tests, also with `-DQUOTEPRESS_SANITIZE=ON`: see [Build](README.md#build). Warnings are errors.
- Format the code with the `.clang-format` of the repository.
- If a scheduler changes, run the simulations and the benchmark, and update the tables in [docs](docs) that differ.

Contributions are under the [Apache License 2.0](LICENSE), as its section 5 says.
