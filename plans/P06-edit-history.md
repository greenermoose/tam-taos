# P06 — Document transactions and safe saving

- **Status:** Not started (target {v})
- **Phase:** PH06

## Goal

Provide reversible edits with reliable file persistence.

## Versions

### 0.6.0

- Define a single authoritative document revision. A command records reversible data or a bounded retained revision; successful application advances the revision, and a new command clears redo. Serialize worker access and invalidate render/search results on change.
- Add Save As, explicit Save, dirty-state tracking and close/reload prompts. Write same-directory temporary output, check errors and external changes, reopen and validate, synchronize then atomically replace after user consent. Preserve originals on any failure and clean owned temporary files.
- For future Poppler-supported edits, serialize include-changes to an owned revision, reopen and swap only on success. Keep the native writer in control of structural changes; never maintain two independently mutable document models.

## Acceptance

- Undo and redo a controlled native edit, reopen saved bytes, cancel save, simulate disk-full and interrupted write, external replacement and failed validation. Original hashes remain unchanged on failure; dirty state survives.
- Test close/reload after unsaved edits and persistence after reopening. Respect permissions, and report signature/encryption limitations.

## Dependencies

Existing libraries and POSIX file interfaces.

## Risks

Save races and partial writes can destroy user data. Keep source identity, check permissions and destination state, and retain a validated revision until save succeeds.

## Open points

Record Fred’s decisions and evidence as this phase develops. Confirm phase
acceptance before advancing.
