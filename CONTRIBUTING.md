<!-- Copyright 2013-2020 Mark Callow -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

## How to contribute to the KTX library and tools.

1. Make sure you have a GitHub account.
2. Fork the repository on GitHub.
3. Make changes to your clone of the repository.
4. Update or supplement the tests as necessary in this 
repository and in the [Conformance Test Suite](https://github.com/KhronosGroup/KTX-Software-CTS/).
5. Submit a pull request against _main_.

If you will be generating documentation with or preparing
distribution archives, you **must** follow
[these instructions](README.md#kwexpansion) to install a
smudge/clean filter for expanding keywords.

## Contributor License Agreemnt

This project welcomes contributions and suggestions. Contributions require you
to agree to a
[Contributor License Agreement (CLA)](https://cla-assistant.io/KhronosGroup/KTX-Software)
declaring that you have the right to, and actually do, grant the rights to use
your contribution.

When you submit a pull request, a CLA bot will determine whether you need to
sign a CLA. Simply follow the instructions provided.

## AI-Assisted Contributions

By submitting a Contribution to this repository, you additionally represent
that, to the extent any of Your Contributions were developed with the
assistance of artificial intelligence tools or AI-generated code, You have
exercised sufficient review, judgment, and creative direction over such tools
and resulting material to reasonably consider it Your original creation, and
You are not aware of any third-party license, intellectual property claim, or
other restriction arising from such use that is associated with any part of
Your Contribution or use thereof.

## Changing the actions a workflow uses

The actions the workflows use are recorded in `.github/workflows/actions.lock`.
After you add, remove or change a `uses:` line, run `gh actions-lock` at the
root of the repository and commit the updated lockfile with your change, as
GitHub's [guide](https://docs.github.com/en/actions/how-tos/secure-your-work/lock-workflow-dependencies)
describes. The command is a GitHub CLI extension, installed with
`gh extension install github/gh-actions-lock`.
