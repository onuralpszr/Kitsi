<!--
SPDX-FileCopyrightText: 2026 Onuralp SEZER <thunderbirdtr@fedoraproject.org>
SPDX-License-Identifier: CC0-1.0
-->

# Contributing

## Commits

* Sign off every commit: `git commit -sm "your message"`
* Write the message as a single sentence
* Do not add co-author trailers or any mention of tooling used to write the change
* No ASCII art, no emoji, no em dashes
* If a longer description is needed, keep it on one line

## Pull requests

* When a pull request holds a single commit, use that commit message as the title
* Keep descriptions short and on one line

## Style

* C++20, formatted with the repository `.clang-format`, enforced by a pre-commit hook
* Run `reuse lint` before pushing, since missing license headers fail CI
