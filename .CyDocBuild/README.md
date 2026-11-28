# Build the Cyprisme manual

The manual uses **CyDoc 0.2.0**, supplied as an archive built from the official
[CyDoc repository](https://github.com/MrMybal/CyDoc). The archive is checked in
because this version is not published to npm. Its SHA-512 integrity is recorded
in `package-lock.json`; do not replace it with a registry package of the same name.

With Node.js 22 or later, run from this directory:

```sh
npm ci
npm run build
npm run check
```

Both commands regenerate `../Documentation/`. Edit `manual/en/` and translate
the corresponding files in `manual/fr/`, retaining IDs, anchors and parent IDs.
Increase English `revision` when changing meaning, then update French
`sourceRevision` after translating. Do not hand-edit generated bundles.

Open `../Documentation/Documentation.html` directly to check the reader,
navigation, search, language selection and narrow layouts. Ship the entire
`Documentation/` directory. Node.js and this workspace are not needed to read it.

Only text and code readers are used; no optional media engine is enabled.
The source-owned `reader.html` supplies the application's page title and
metadata while retaining CyDoc's classic-script offline bootstrap. `notices.mjs`
copies this entry template after compilation.
The CyDoc MIT notice and the viewer's bundled dependency notices are copied to
`Documentation/DocData/licenses/` by `notices.mjs` after generation.
