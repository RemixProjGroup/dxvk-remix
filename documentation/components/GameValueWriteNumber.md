# Game Value Write Number

Writes a number to a game value \(remixapi\_SetGameValue\)\.<br/><br/>Writes the value under the key only when it changes, so other writers of the same key, such as the game's plugin, are not overwritten every frame\. The last writer wins\.

## Component Information

- **Name:** `GameValueWriteNumber`
- **UI Name:** Game Value Write Number
- **Version:** 1
- **Categories:** Act

## Input Properties

| Property | Display Name | Type | IO Type | Default Value | Optional |
|----------|--------------|------|---------|---------------|----------|
| key | Key | String | Input | "" | No | 
| value | Value | Float | Input | 0\.0 | No | 
| enabled | Enabled | Bool | Input | true | Yes | 
| clearOnCleanup | Clear On Cleanup | Bool | Input | true | Yes | 

### Key

The game\-value key to write\. Use the prefix 'logic\.' for values only graphs use, such as a value one graph writes and another reads\.


### Value

A number\. It is written with 9 significant digits, which Game Value Read Number reads back unchanged\. Infinity and NaN are never written\.


### Enabled

If false, nothing is written and the key keeps its last value\.


### Clear On Cleanup

If true, the key is removed when the graph is unloaded or the key input changes, unless something else has written the key since\.


## State Properties

| Property | Display Name | Type | IO Type | Default Value | Optional |
|----------|--------------|------|---------|---------------|----------|
| writtenKey |  | String | State | "" | No | 
| writtenText |  | String | State | "" | No | 
| isCurrent |  | Bool | State | false | No | 

### 

The key this component last wrote\.


### 

The text this component last wrote\.


### 

True while the last written text is this component's value\.


## Usage Notes

This component is part of the RTX Remix graph system. It is intended for use in the Remix Toolkit and Runtime only.

---
[← Back to Component Index](index.md)
