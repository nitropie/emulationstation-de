--  SPDX-License-Identifier: MIT
--
--  ES-DE Frontend
--  002_launch_presets.sql
--
--  The v2 launch-preset store: user presets, per-game defaults (a preset or an ad-hoc
--  configuration), system defaults and per-game ad-hoc configurations. The option-set JSON is
--  opaque text. Preset UUIDs may name device presets as well as user presets, so these columns
--  intentionally carry no foreign key.

CREATE TABLE user_presets (
             uuid             TEXT PRIMARY KEY,
             name             TEXT NOT NULL,
             system           TEXT NOT NULL,
             launcher_label   TEXT NOT NULL,
             option_set_json  TEXT NOT NULL
           );

CREATE INDEX idx_user_presets_system ON user_presets(system, name);

CREATE TABLE user_game_defaults (
             system       TEXT NOT NULL,
             game_key     TEXT NOT NULL,
             preset_uuid  TEXT,
             ad_hoc       INTEGER NOT NULL DEFAULT 0 CHECK (ad_hoc IN (0, 1)),
             PRIMARY KEY (system, game_key),
             CHECK ((ad_hoc = 0 AND preset_uuid IS NOT NULL) OR
                    (ad_hoc = 1 AND preset_uuid IS NULL))
           );

CREATE TABLE user_system_defaults (
             system       TEXT PRIMARY KEY,
             preset_uuid  TEXT NOT NULL
           );

CREATE TABLE ad_hoc_configs (
             system             TEXT NOT NULL,
             game_key           TEXT NOT NULL,
             option_set_json    TEXT NOT NULL,
             source_preset_uuid TEXT NOT NULL,
             PRIMARY KEY (system, game_key)
           );
