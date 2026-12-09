# Rtx Option Write Vector2

Writes a Vector2 or Vector2i option while the graph runs\.<br/><br/>The value goes into an in\-memory option layer for Remix Logic at the given priority\. It is never saved, and it is removed when the component is disabled or the graph is destroyed\. Vector2 options blend with the layers below by Strength\. Vector2i options apply when Strength reaches 0\.5\.<br/><br/>Writes happen only while rtx\.graph\.enableOptionWrites is on\. Options a graph cannot write \(user settings, options without a saved value, and options read only at start\-up\) are refused and logged once\.

## Component Information

- **Name:** `RtxOptionWriteVector2`
- **UI Name:** Rtx Option Write Vector2
- **Version:** 1
- **Categories:** Act

## Input Properties

| Property | Display Name | Type | IO Type | Default Value | Optional |
|----------|--------------|------|---------|---------------|----------|
| optionName | Option Name | String | Input | "" | No | 
| value | Value | Float2 | Input | \[0\.0, 0\.0\] | No | 
| enabled | Enabled | Bool | Input | true | Yes | 
| strength | Strength | Float | Input | 1\.0 | Yes | 
| priority | Priority | Float | Input | 10000\.0 | Yes | 

### Option Name

The full name of the RTX option to write \(e\.g\., 'rtx\.someOption'\)\.


### Value

The value to write\. It is rounded per component for a Vector2i option, and clamped to the option's limits\.


### Enabled

If false, the component's value is removed and the option returns to what the other layers set\.


### Strength

The blend strength of the value \(0\.0 = no effect, 1\.0 = full effect\)\. Float and vector options blend with the layers below; Bool, Int and Vector2i options apply when it reaches 0\.5\. If two components write the same option at the same priority, the higher strength wins\.


**Value Constraints:**

- **Minimum Valid Value:** 0\.0
- **Maximum Valid Value:** 1\.0

### Priority

The priority of the option layer the value is written to\. Numbers are rounded to the nearest positive integer\. Higher values are blended on top of lower values, including the layers of Rtx Option Layer Action components\.


**Value Constraints:**

- **Minimum Valid Value:** 100\.0
- **Maximum Valid Value:** 10000000\.0
- **Suggested Minimum:** 1000\.0
- **Suggested Maximum:** 20000\.0
- **UI Step:** 100\.0

## State Properties

| Property | Display Name | Type | IO Type | Default Value | Optional |
|----------|--------------|------|---------|---------------|----------|
| cachedOptionName |  | String | State | "" | No | 
| resolvedOption |  | Hash | State | 0x0 | No | 
| holdsLayer |  | Bool | State | false | No | 
| heldPriority |  | Float | State | 0\.0 | No | 
| hasWritten |  | Bool | State | false | No | 
| lastValue |  | Float4 | State | \[0\.0, 0\.0, 0\.0, 0\.0\] | No | 
| lastStrength |  | Float | State | 0\.0 | No | 
| logged |  | Bool | State | false | No | 

### 

The option name the option was looked up for\.


### 

The option that was looked up, or 0 when the name was refused\.


### 

True while the component holds a reference to its option layer\.


### 

The priority the held option layer was acquired for\.


### 

True while the layer holds the component's value\.


### 

The clamped value the component last wrote\.


### 

The strength the component last wrote its value with\.


### 

True once a refusal of the option name was logged\.


## Output Properties

| Property | Display Name | Type | IO Type | Default Value | Optional |
|----------|--------------|------|---------|---------------|----------|
| applied | Applied | Bool | Output | false | No | 

### Applied

True while the component's value is in its option layer\. False when writes are off \(rtx\.graph\.enableOptionWrites\), the component is disabled, the option was refused, or a stronger component writes the same option at the same priority\.


## Usage Notes

This component is part of the RTX Remix graph system. It is intended for use in the Remix Toolkit and Runtime only.

---
[← Back to Component Index](index.md)
