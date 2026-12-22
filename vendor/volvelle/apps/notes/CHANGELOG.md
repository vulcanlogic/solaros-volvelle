# Changelog

All notable changes to the notes utility are documented here.

## [Unreleased]

### Added

- Notes logbook ROM: type an entry, it appends to `notes/log.md` and queues a sync job over the RRCP spool; the app host graph drains the job, logs it, and the ROM consumes the receipt.
- Host graph (`graphs/host.json`): clock/Tick → mailbox/Watch → mailbox/Record → storage/Append + storage/WriteKV → mailbox/Publish.
- Spool client helpers (`lib/spool.tal`): job enqueue with a ROM-owned `.seq` counter, receipt polling; TAP-tested.
- Metadata declares the Volvelle platform degree (`57` = 100K) and the utility bundle degree (`58` = 128K).
