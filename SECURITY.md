# Security Policy

## Supported versions

WonderWall is in early development. No release is currently designated as supported.
Security fixes will be made on the `development` branch first and included in a release when releases are published.

## Security design

What WonderWall trusts, how it handles each input, the built-in controls, the
recommended deployment and the limits of the design: [docs/security.md](docs/security.md).

## Reporting a vulnerability

Please do not report security vulnerabilities in public issues or discussions.

Use GitHub's **Private vulnerability reporting** feature on this repository's Security tab to send a confidential report to the maintainers. Include:
- A short description of the issue and its potential impact.
- Steps to reproduce, or a proof of concept that does not expose real data.
- The affected commit, branch, platform, and build configuration, if known.

Do not include passwords, access tokens, private keys, personal data, or other real secrets in a report.

We will acknowledge reports as soon as reasonably practical, investigate them, and coordinate a fix and disclosure with the reporter. As this is an early-stage project, no fixed response-time SLA is currently offered.

## Scope

Reports concerning WonderWall source code, build/release workflows, and project-controlled configuration are in scope. Attacks requiring physical access to an unattended kiosk, vulnerabilities in third-party applications launched by WonderWall, and issues in unsupported platform components should clearly identify those dependencies.
