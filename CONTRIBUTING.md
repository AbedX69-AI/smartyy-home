# Contributing

This is a personal proof-of-concept project. These notes are mostly for future
me, but they apply to anyone sending a patch.

## Setup

```bash
git clone https://github.com/AbedX69-AI/smartyy-home.git
cd smartyy-home

pip install pre-commit && pre-commit install   # fast checks on every commit

# Per-area deps, as needed
pip install -r cloud-backend/requirements.txt
npm --prefix admin-panel install
npm --prefix phone-app install
```

Firmware needs ESP-IDF v5.3.2.

## Before you push

```bash
make -C tests/host              # firmware unit tests — no ESP toolchain needed
pytest cloud-backend/tests -q
npm --prefix admin-panel test
node phone-app/scripts/parse-check.js

npx eslint .
ruff check cloud-backend tests/load
```

CI runs all of the above plus a real `idf.py build` for all six devices. That
build is the only place firmware is genuinely compiled — the local host suite
checks logic against stubs, not the ESP-IDF toolchain.

## Style

Configured, not argued about: `.clang-format`, `.editorconfig`,
`pyproject.toml`, `eslint.config.js`, `.prettierrc.json`.

- **Python / JavaScript** are formatted repo-wide. Run `ruff format` and
  `prettier --write`.
- **C/C++** is formatted on the files you touch. Run `clang-format -i` on them.
  The tree is not uniformly formatted yet and that is deliberate — see
  [ADR 0006](docs/architecture/decisions/0006-incremental-firmware-formatting.md).

## Comments

Explain **why**, not what. The code already says what it does.

```cpp
// Bad — restates the code
// Increment the counter
counter++;

// Good — explains a decision the code cannot
// A peer that answered "BUSY" has a working radio; the command was refused.
// Retrying on four more transports collects the same refusal four more times.
return ESP_FAIL;
```

Every non-trivial public function gets a doc comment covering what it does,
what the parameters mean, and what it returns on failure.

## Touching the wire protocol

Read [`docs/protocol/PROTOCOL-V2.md`](docs/protocol/PROTOCOL-V2.md) first.

- Enum values are on the wire. **Never renumber an existing one.**
- Changing a packet layout means bumping `PROTO_VERSION` and re-flashing
  everything. There is no compatibility mode.
- Packet sizes are pinned by `static_assert` _and_ by a test. Both firing is
  the intended outcome of an accidental layout change.
- Add a case to `tests/host/test_protocol_v2.cpp` for anything new.

## Commits

Conventional-ish prefixes: `feat:`, `fix:`, `refactor:`, `chore:`, `docs:`,
`style:`, `test:`.

Say **why** in the body, not just what. If a change fixes something subtle,
describe the failure it prevents — that is the part nobody can reconstruct
from the diff.

Keep mechanical reformatting in its own commit so real changes stay readable.

## Decisions

If a choice will look arbitrary or wrong to someone reading the code later,
write an ADR in
[`docs/architecture/decisions/`](docs/architecture/decisions/). Context,
decision, consequences — one page. Skip it when the code speaks for itself.

## Secrets

Never commit a `.env`. Put placeholders in `.env.example`. A pre-commit hook
refuses `.env` files and scans for private keys, but do not rely on it.

## Docs

If you change behaviour a document describes, update the document in the same
commit. A confidently wrong document costs more than a missing one — this repo
carried a README claiming the mobile app was "planned" for months after it was
built.
