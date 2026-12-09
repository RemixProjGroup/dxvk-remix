# Game Value Read String

Reads a game value as text\.<br/><br/>Plugins write values via remixapi\_SetGameValue\(key, value\) in remix\_c\.h, and graphs with the Game Value Write components\. This component outputs the text under the given key, or the default when the key has not been set\.

## Component Information

- **Name:** `GameValueReadString`
- **UI Name:** Game Value Read String
- **Version:** 1
- **Categories:** Sense

## Input Properties

| Property | Display Name | Type | IO Type | Default Value | Optional |
|----------|--------------|------|---------|---------------|----------|
| key | Key | String | Input | "" | No | 
| defaultValue | Default | String | Input | "" | No | 

### Key

The game\-value key to read \(e\.g\. 'logic\.weatherName'\)\. Plugins publish values under this key via remixapi\_SetGameValue in remix\_c\.h\.


### Default

Value emitted when the key has not been set\.


## Output Properties

| Property | Display Name | Type | IO Type | Default Value | Optional |
|----------|--------------|------|---------|---------------|----------|
| value | Value | String | Output | "" | No | 

### Value

The current text of the game value, unchanged\.


## Usage Notes

This component is part of the RTX Remix graph system. It is intended for use in the Remix Toolkit and Runtime only.

---
[← Back to Component Index](index.md)
