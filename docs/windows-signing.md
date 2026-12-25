# Signing the Windows build

Releases are not signed, so SmartScreen warns about them and a managed computer may
refuse them. Signing needs an identity that only the project's owner can register.
Gathered from web searches in December 2026; check each before paying or applying.

| Route | Cost | Notes |
| --- | --- | --- |
| Microsoft Store (MSIX) | free for individuals | Microsoft signs the package. The computer must allow the Store. |
| SignPath Foundation | free | Signs the `.exe` files for open source. They review the project and can refuse a little-known one. The publisher shown is SignPath Foundation. |
| Certum Open Source certificate | about €69 a year | In your own name. Signing from CI takes extra setup. |
| Azure Artifact Signing | $9.99 a month | Individuals only in the US and Canada. |

A signature does not remove SmartScreen's warning at once, and antivirus software such
as Apex One can still block a signed program until IT allows it.

## Microsoft Store

1. Register at <https://storedeveloper.microsoft.com> and reserve the name.
2. From Product management → Product identity, set three repository variables
   (Settings → Secrets and variables → Actions → Variables): `MSIX_NAME`,
   `MSIX_PUBLISHER` (starts with `CN=`) and `MSIX_PUBLISHER_NAME`.
3. Run CI, download the `microsoft-store-package` artifact and upload
   `pagemoth.msix` in a new submission. It asks why the app needs `runFullTrust`:
   it is an ordinary desktop program.
