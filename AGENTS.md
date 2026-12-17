# RePaste agent instructions

Read `docs/SPECIFICATION.md` and `docs/IMPLEMENTATION_PLAN.md` before making changes. The specification defines product behavior; the plan defines the approved development sequence. Verify the actual repository state rather than assuming work has been completed.

- Prioritize responsiveness, then low CPU/RAM usage, within the security, compatibility and functional requirements. Prefer the simplest sufficient native implementation; avoid speculative abstractions, unnecessary dependencies, polling and work on the UI thread that can block input.
- Do not silently change agreed requirements, expand scope, weaken security, or introduce paid services. Surface material conflicts and unresolved decisions. Do not bypass a phase gate by silently dropping a requirement.
- Keep changes focused on the current work package. Test important behavior and regressions, not trivial implementation details. Report actual build/test results, environment and untested cases; do not claim Windows desktop integration was validated by CI alone.
- Use standard free GitHub-hosted runners for this public repository. No larger runners, paid resources, routine artifact uploads or Actions caches. Never commit credentials, real clipboard data, personal data, local databases or private backups. Do not embed shared provider secrets in distributed binaries.
- Maintain concise English documentation. Update the authoritative section when behavior or decisions change. Do not duplicate code, build commands or requirements across documents. Add a separate document only if needed. At the end of a work package, update the plan's progress section with evidence, blockers and next action.
- Do not publish a release or change repository visibility, licensing or billing settings without owner approval. Do not start full feature development until the Phase 0 prototype gate is reviewed.
