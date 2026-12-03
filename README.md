# Coitube for Nintendo DSi

Coitube is an independent Nintendo DSi homebrew search client. The source bundle and build instructions are in [`Coitube_DSi_v0.4.0_source.tar.gz`](./Coitube_DSi_v0.4.0_source.tar.gz).

The first milestone is online video search (titles and channels). This is not a full YouTube client and does not currently play YouTube videos.

## Build

GitHub Actions is configured to run the BlocksDS build when the source bundle and workflow are committed. The resulting `coitube.nds` will be available as a workflow artifact only if the target build succeeds.

See the source bundle's `coitube_dsi/README.md` for relay setup, DSi Wi-Fi notes, controls, and build details.
