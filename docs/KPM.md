# kpm repository and KEA format, version 1

kpm is the native package manager for keshOS Cookie. Its command-line workflow and install model build on **zen** by Rishies2010. The preserved [zen source and MIT notice](../userland/files/zen/zen.c) and the repository [license](../LICENSE) retain that attribution. kpm uses the existing keshOS HTTP client, lwIP and BearSSL.

## Client configuration

The default index is `https://keshpackages.vercel.app/v1/index.json`. Set the index URL and public key in `/etc/kpm.conf`, or override them on the command line before the command.

```ini
repository=https://keshpackages.vercel.app/v1/index.json
key=/etc/kpm/repo.pub
```

```sh
kpm --repo file:///mnt/drv1/packages/index.json --key /mnt/drv1/packages/repo.pub sync
kpm sync
kpm search editor
kpm info editor
kpm install editor
kpm list
kpm update
kpm update editor
kpm remove editor
```

Each command that reads the repository uses the verified cached index for the configured URL and key. Run `sync` after changing repositories, rotating keys, or publishing an update. `list`, `remove` and the installed part of `info` work offline. `install` resolves missing dependencies, `update` upgrades an installed package or all installed packages, and `remove` refuses to break installed dependencies. Downgrades are not performed. HTTPS repositories should serve direct responses at the declared URLs. `file:///…` is available for local signed repositories and uses the same checks.

## Publishing a signed index

Publish `index.json` and its binary signature `index.json.sig`. The JSON has exactly five top-level fields. Objects accept fields in any order and reject duplicate or unknown keys. Strings use printable ASCII without JSON escapes. Integers are unsigned decimal through 4,294,967,295, with no leading zero except for zero. The bytes sent to the client must match the exact signed bytes, including whitespace and line endings.

```json
{
  "schema": 1,
  "architecture": "x86_64",
  "serial": 1,
  "expires": 1893456000,
  "packages": [
    {
      "name": "editor",
      "version": "1.2.0",
      "description": "A text editor",
      "depends": ["editor-data>=1.0.0"],
      "file": "editor-1.2.0.kea",
      "sha256": "0000000000000000000000000000000000000000000000000000000000000000"
    }
  ]
}
```

Replace the expiry with the publication's UTC Unix timestamp for expiry, and replace the example digest with the lowercase SHA-256 of the complete KEA file. Include a record for each dependency offered by the repository. Increase `serial` for every content change, including a renewed expiry. The client rejects an expired index, a lower serial than its verified cache for the same URL and key, and a reused serial with different bytes. The guest clock must be set correctly.

There is at most one release per package in an index. Names have up to 47 characters, start with a lowercase letter or digit, and contain only lowercase letters, digits and hyphens. Versions contain three unsigned numeric components, such as `1.2.0`. Each dependency is `name>=MAJOR.MINOR.PATCH`. Descriptions have up to 159 characters. A package filename is exactly `<name>-<version>.kea`. Serve the package and its binary signature `<name>-<version>.kea.sig` in the index directory. The client supports 128 packages per index, 16 dependencies per package and a 512 KiB index.

Both signature files use RSA PKCS#1 v1.5 with SHA-256 over the entire corresponding file. The trusted key file contains one lowercase hexadecimal RSA modulus, optionally followed by a newline. It uses 2048–4096 bits and exponent 65537. The official key is provisioned separately through a trusted channel. A server-supplied key is never accepted as a trust root.

```sh
openssl genpkey -algorithm RSA -pkeyopt rsa_keygen_bits:3072 -out private.pem
openssl rsa -in private.pem -noout -modulus | cut -d= -f2 | tr A-F a-f > repo.pub
openssl dgst -sha256 -sign private.pem -out index.json.sig index.json
openssl dgst -sha256 -sign private.pem -out editor-1.2.0.kea.sig editor-1.2.0.kea
```

Keep `private.pem` outside the published files. Distribute `repo.pub` out of band. An unsigned bootstrap index remains unusable for package operations until the signed index and trusted key are available.

## KEA package bytes

1. Four ASCII bytes `KEA1`.
2. One little-endian unsigned 32-bit manifest length.
3. The exact JSON manifest bytes, at most 32 KiB.
4. Raw file bytes in manifest order, with each size given by `files`. No padding, extra records, or trailing bytes follow.

The manifest's `name`, `version`, `description` and `depends` must exactly match the index record, including dependency order. The package limit is 16 MiB and 64 files.

```json
{
  "name": "editor",
  "version": "1.2.0",
  "description": "A text editor",
  "depends": ["editor-data>=1.0.0"],
  "architecture": "x86_64",
  "files": [
    {"path":"bin/editor","size":3},
    {"path":"usr/share/editor/help.txt","size":2}
  ]
}
```

This byte-layout example ends with five raw payload bytes. For a real package, use the sizes of the native keshOS executables and data files. A minimal builder is:

```python
import hashlib, json, pathlib, struct

m = json.loads(pathlib.Path("manifest.json").read_bytes())
payloads = [pathlib.Path("payload", f["path"]).read_bytes() for f in m["files"]]
for f, data in zip(m["files"], payloads):
    f["size"] = len(data)
manifest = json.dumps(m, separators=(",", ":")).encode("ascii")
kea = b"KEA1" + struct.pack("<I", len(manifest)) + manifest + b"".join(payloads)
pathlib.Path(f'{m["name"]}-{m["version"]}.kea').write_bytes(kea)
print(hashlib.sha256(kea).hexdigest())
```

Payloads may place regular files in `bin/<filename>` or `usr/share/<package>/…`. Paths are relative, lowercase and shorter than 127 bytes. Components start with a letter or digit, contain only lowercase letters, digits, periods, hyphens and underscores, and may not end in a period. The format has no links, device nodes, compression or install scripts. Duplicate paths and conflicts with unowned files or other packages are rejected.

For a graphical Harp application, include `usr/share/<package>/harp.launch` in the signed manifest. Use two LF-terminated ASCII lines. The first is the display name (up to 30 characters). The second is the absolute `/bin/<program>` path. Harp registers the entry while the executable is installed. The entry runs with the signed-in account's UID and GID. Applications written for the original global Harp IPC must be rebuilt against the account-aware API before they can use this launcher.

```text
Example Editor
/bin/editor
```

## Installed state and recovery

kpm keeps the signed cached index, a versioned local database and a transaction journal under `/var/lib/kpm`. Before replacing live files, it checks package hashes and signatures, validates the manifests and ownership, and stages the entire operation. Changes to package files and the installed database use the same transaction. The next command restores an interrupted transaction without a commit marker and finishes cleanup of committed transactions. Empty directories created during staging or installation may remain. Recovery covers process interruption and reported I/O failures. Durability after a power cut also depends on FAT and device writeback.


## Package Manager and optional applications

Open **Package Manager** from Harp's application menu. Use **Sync repository** to refresh the verified index. The filter matches package names and descriptions. Package Manager invokes `/bin/kpm` for synchronization, installation, upgrades and removal, so the same repository configuration, trust root and transaction rules apply.

The serial 2 release contains `hello 1.0.0`, `lite 1.11.0` and the NetSurf 3.12 development snapshot packaged as `netsurf 3.12.0`. The last two are optional. You can launch them from Console after installation.

```sh
kpm sync
kpm install lite
kpm install netsurf
lite /mnt/drv1/document.txt
netsurf https://keshpackages.vercel.app/v1/index.json
```

For manual publication, extract the serial 2 archive and serve the index, package files and their matching binary signatures under `/v1/`. Distribute the existing `repo.pub` through the trusted channel. Keep the NetSurf source archive available alongside the binary distribution. The package ZIP contains the original signed `hello` bytes from serial 1.

The [Lite port](../packages/lite/README.md) reuses the keshOS Lua runtime and software renderer. NetSurf uses the saved framebuffer port with resources under `/usr/share/netsurf`. For a package build, set `NS_FONT_PATH=/usr/share/netsurf/fonts` and `NS_RES_PATH=/usr/share/netsurf/res/` when building the NetSurf port. The package uses its included CA bundle and keeps browsing state on the Storage volume.
