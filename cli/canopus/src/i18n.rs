//! Compile module-local TOML translations into the same CI18 format as Manager.
use anyhow::{Context, Result, bail, ensure};
use std::collections::BTreeMap;
use std::fs;
use std::path::Path;

const LOCALES: [&str; 4] = ["en-US", "zh-CN", "zh-TW", "ja-JP"];
pub const RESOURCE: &str = "build/i18n/i18n.bin";
type Strings = BTreeMap<String, String>;

pub struct Catalog {
    keys: Vec<String>,
    bytes: Vec<u8>,
}

impl Catalog {
    pub fn read(project: &Path) -> Result<Option<Self>> {
        let dir = project.join("i18n");
        if !dir.try_exists()? {
            return Ok(None);
        }
        let mut translations = BTreeMap::new();
        for entry in fs::read_dir(&dir)? {
            let path = entry?.path();
            if path.extension().is_none_or(|ext| ext != "toml") {
                continue;
            }
            let index = LOCALES
                .iter()
                .position(|&tag| path.file_stem().is_some_and(|s| s == tag))
                .with_context(|| format!("unsupported locale in {}", path.display()))?;
            let strings: Strings = toml::from_str(&fs::read_to_string(&path)?)
                .with_context(|| format!("expected a flat string table in {}", path.display()))?;
            translations.insert(index as u32 + 1, strings);
        }
        Self::compile(&translations).map(Some)
    }

    fn compile(translations: &BTreeMap<u32, Strings>) -> Result<Self> {
        let english = translations
            .get(&1)
            .context("i18n/en-US.toml is required")?;
        ensure!(
            (1..=4096).contains(&english.len()),
            "expected 1..4096 keys in i18n/en-US.toml"
        );
        for key in english.keys() {
            ensure!(
                key.starts_with(|c: char| c.is_ascii_uppercase())
                    && key
                        .bytes()
                        .all(|c| c.is_ascii_uppercase() || c.is_ascii_digit() || c == b'_'),
                "invalid i18n key {key:?}, use UPPER_SNAKE_CASE"
            );
        }
        let mut bytes = b"CI18".to_vec();
        bytes.extend((english.len() as u32).to_le_bytes());
        bytes.extend((translations.len() as u32).to_le_bytes());
        bytes.resize(12 + 12 * translations.len(), 0);
        for (i, (&locale, table)) in translations.iter().enumerate() {
            let name = LOCALES[locale as usize - 1];
            if let Some(key) = table.keys().find(|key| !english.contains_key(*key)) {
                bail!("i18n/{name}.toml: {key} is absent from en-US.toml");
            }
            let start = bytes.len();
            for (key, fallback) in english {
                let value = table.get(key).unwrap_or(fallback);
                ensure!(!value.contains('\0'), "i18n/{name}.toml: NUL in {key}");
                bytes.extend(value.as_bytes());
                bytes.push(0);
            }
            let length = bytes.len() - start;
            ensure!(
                length <= u16::MAX as usize,
                "i18n/{name}.toml exceeds 65535 bytes"
            );
            let pos = 12 + i * 12;
            bytes[pos..pos + 4].copy_from_slice(&locale.to_le_bytes());
            bytes[pos + 4..pos + 8].copy_from_slice(&(start as u32).to_le_bytes());
            bytes[pos + 8..pos + 12].copy_from_slice(&(length as u32).to_le_bytes());
        }
        Ok(Self {
            keys: english.keys().cloned().collect(),
            bytes,
        })
    }

    pub fn generate(&self, build: &Path) -> Result<()> {
        let dir = build.join("i18n");
        fs::create_dir_all(&dir)?;
        let mut c = String::from("#pragma once\n");
        let mut rust = String::new();
        for (id, key) in self.keys.iter().enumerate() {
            c.push_str(&format!("#define STR_{key} {id}u\n"));
            rust.push_str(&format!("pub const STR_{key}: u32 = {id};\n"));
        }
        fs::write(dir.join("canopus_strings.h"), c)?;
        fs::write(dir.join("canopus_strings.rs"), rust)?;
        fs::write(dir.join("i18n.bin"), &self.bytes)?;
        Ok(())
    }

    // Each target can be rebuilt separately. A shared header alone cannot tell
    // whether every ELF was rebuilt after a key was added or deleted.
    pub fn stamp(&self) -> String {
        canopus_package::hex_sha256(self.keys.join("\n").as_bytes())
    }

    pub fn checked_hash(&self, project: &Path) -> Result<String> {
        ensure!(
            fs::read(project.join(RESOURCE)).is_ok_and(|b| b == self.bytes),
            "module language pack is stale or missing, run `canopus build`"
        );
        Ok(canopus_package::hex_sha256(&self.bytes))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn ci18_has_deterministic_ids_and_bakes_in_fallback() {
        let mut tables = BTreeMap::from([
            (
                1,
                Strings::from([("Z".into(), "end".into()), ("A".into(), "a".into())]),
            ),
            (4, Strings::from([("A".into(), "あ".into())])),
        ]);
        let pack = Catalog::compile(&tables).unwrap();
        assert_eq!(pack.keys, ["A", "Z"]);
        let mut expected = b"CI18".to_vec();
        for word in [2u32, 2, 1, 36, 6, 4, 42, 8] {
            expected.extend(word.to_le_bytes());
        }
        expected.extend("a\0end\0あ\0end\0".as_bytes());
        assert_eq!(pack.bytes, expected);
        tables
            .get_mut(&4)
            .unwrap()
            .insert("TYPO".into(), "extra".into());
        assert!(Catalog::compile(&tables).is_err());
    }
}
