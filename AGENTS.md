# Working on this workshop with an agent

Start at the [workshop README](README.md) and use the [same first lab](docs/first-hour.md) a person would follow. For KitProg3, ModusToolbox and the sensor shell, consult [`$psoc-edge-e84`](.agents/skills/psoc-edge-e84/SKILL.md). Use [`$hardware-bringup`](.agents/skills/hardware-bringup/SKILL.md) for another board or component.

- Work from the kit folder on its real path. Use the project-local host environment and keep generated work in the checkout. Avoid mapped drives, junctions and machine-wide startup changes for this project.
- Identify the exact target before writing firmware. Use a full probe serial. Confirm the per-kit recovery route. Return borrowed hardware to the agreed image, firmware state and baud.
- Use the smallest observable test first. Record commands and observed results in [the verification record](docs/verification.md) when suitable for sharing. Keep private raw traces in `logs/` and research archives in `lab-notes/` when present.
- Keep explanations in one place and link to them. The first lab should work without chat history, internal tracking, or proprietary sample binaries in Git. Mark hardware results, vendor documentation, and unverified options distinctly.
- Fetch upstream examples with Project Creator. Keep vendor trees, dependencies, per-board backups, individual project material and raw captures outside the public repository. Keep public history separate from earlier private bench history.
