# P12 — Desktop integration and accessibility

- **Status:** Not started (target {v})
- **Phase:** PH12

## Goal

Make the app natural to use in a Tamlinux graphical session.

## Versions

### 0.12.0

- Install app ID, icon, desktop entry and PDF MIME capability under PREFIX; integrate open-with/file-manager paths and native file dialogs. Follow the shared keyboard conventions and document bindings.
- Add print preview and PDF output, plus printer handoff through available desktop facilities without a new mandatory library. Honor print permissions and report unavailable print services.
- Complete focus traversal, keyboard-only operations, accessible labels, scalable UI and clear errors. Use tam-atom capabilities; document common toolkit gaps and address them in the owning project.

## Acceptance

- Install/uninstall in a temporary prefix, exercise open-with and file argument handling, fractional scale, keyboard-only editing, print preview and output. Check UI size on small and large displays.
- Interactive tam-pane trial verifies observable focus, selection, shortcuts and reading/editing workflows.

## Dependencies

Fixed dependencies and existing optional system print service where available.

## Risks

Toolkit accessibility and native dialogs may need shared development. Do not claim unsupported integrations; confirm prerequisites with an actual desktop trial.

## Open points

Record Fred’s decisions and evidence as this phase develops. Confirm phase
acceptance before advancing.
