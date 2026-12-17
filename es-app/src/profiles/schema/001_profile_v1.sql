--  SPDX-License-Identifier: MIT
--
--  ES-DE Frontend
--  001_profile_v1.sql
--
--  The v1 profile store schema: play status, revision history, scope heads, profile metadata,
--  settings, per-system and per-game preferences, custom collections, override blobs and launch
--  configuration records.

CREATE TABLE play_status (
             system        TEXT NOT NULL,
             record_type   TEXT NOT NULL CHECK (record_type IN ('game', 'folder')),
             record_path   TEXT NOT NULL,
             favorite      INTEGER NOT NULL DEFAULT 0 CHECK (favorite IN (0, 1)),
             completed     INTEGER NOT NULL DEFAULT 0 CHECK (completed IN (0, 1)),
             playcount     INTEGER NOT NULL DEFAULT 0 CHECK (playcount >= 0),
             playtime_sec  INTEGER NOT NULL DEFAULT 0 CHECK (playtime_sec >= 0),
             lastplayed    TEXT,
             PRIMARY KEY (system, record_type, record_path)
           );

CREATE TABLE revisions (
             rev_id          INTEGER PRIMARY KEY AUTOINCREMENT,
             scope_type      TEXT NOT NULL CHECK (scope_type IN (
                               'profile_meta',
                               'ui_settings',
                               'system_prefs',
                               'game_prefs',
                               'collection',
                               'game_launch'
                             )),
             scope_key       TEXT NOT NULL,
             parent_rev_id   INTEGER REFERENCES revisions(rev_id) ON DELETE SET NULL,
             restored_from   INTEGER REFERENCES revisions(rev_id) ON DELETE SET NULL,
             created_at      TEXT NOT NULL,
             source          TEXT NOT NULL CHECK (source IN ('seed', 'migration', 'ui',
                                                             'emulator_exit', 'rollback')),
             label           TEXT,
             pinned          INTEGER NOT NULL DEFAULT 0 CHECK (pinned IN (0, 1)),
             summary         TEXT NOT NULL,
             payload_json    TEXT NOT NULL,
             payload_sha256  TEXT NOT NULL
           );

CREATE INDEX idx_revisions_scope ON revisions(scope_type, scope_key, rev_id DESC);

CREATE TABLE scope_heads (
             scope_type     TEXT NOT NULL,
             scope_key      TEXT NOT NULL,
             active_rev_id  INTEGER NOT NULL REFERENCES revisions(rev_id),
             PRIMARY KEY (scope_type, scope_key)
           );

CREATE TABLE profile_meta (
             profile_id    TEXT PRIMARY KEY,
             display_name  TEXT NOT NULL,
             avatar_id     TEXT NOT NULL
           );

CREATE TABLE ui_settings (
             key         TEXT PRIMARY KEY,
             value_type  TEXT NOT NULL CHECK (value_type IN ('bool', 'int', 'float', 'string')),
             value_text  TEXT NOT NULL
           );

CREATE TABLE system_prefs (
             system                 TEXT PRIMARY KEY,
             alternative_emulator   TEXT,
             launch_on_other_screen INTEGER NOT NULL DEFAULT 1
                                    CHECK (launch_on_other_screen IN (0, 1))
           );

CREATE TABLE game_prefs (
             system             TEXT NOT NULL,
             record_type        TEXT NOT NULL CHECK (record_type IN ('game', 'folder')),
             record_path        TEXT NOT NULL,
             hidden             INTEGER NOT NULL DEFAULT 0 CHECK (hidden IN (0, 1)),
             hidemetadata       INTEGER NOT NULL DEFAULT 0 CHECK (hidemetadata IN (0, 1)),
             collectionsortname TEXT,
             screen             TEXT,
             controller         TEXT,
             altemulator        TEXT,
             PRIMARY KEY (system, record_type, record_path)
           );

CREATE TABLE custom_collections (
             name TEXT PRIMARY KEY
           );

CREATE TABLE custom_collection_items (
             collection_name TEXT NOT NULL REFERENCES custom_collections(name)
                             ON DELETE CASCADE,
             system          TEXT NOT NULL,
             record_path     TEXT NOT NULL,
             PRIMARY KEY (collection_name, system, record_path)
           );

CREATE TABLE override_blobs (
             sha256   TEXT PRIMARY KEY,
             content  BLOB NOT NULL
           );

CREATE TABLE game_launch_configs (
             system             TEXT NOT NULL,
             record_path        TEXT NOT NULL,
             alt_emulator       TEXT,
             launch_args_json   TEXT,
             env_overrides_json TEXT,
             shader_preset      TEXT,
             controller_profile TEXT,
             PRIMARY KEY (system, record_path)
           );

CREATE TABLE game_launch_files (
             rev_id    INTEGER NOT NULL REFERENCES revisions(rev_id) ON DELETE CASCADE,
             emulator  TEXT NOT NULL,
             rel_path  TEXT NOT NULL,
             sha256    TEXT NOT NULL REFERENCES override_blobs(sha256),
             PRIMARY KEY (rev_id, emulator, rel_path)
           );
