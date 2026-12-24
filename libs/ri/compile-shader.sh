#!/bin/sh
# Compiles one .slang file into the artifacts RIProgram::loadShaderStage() reads.
# Usage: compile-shader.sh <metal|spirv> <input.slang> <output without extension> <stage:entry,stage:entry...>
# Environment: SLANGC - path to the Slang compiler
set -e

SLANGC=${SLANGC:-slangc}
target=$1
input=$2
output=$3
entries=$4

mkdir -p "$(dirname "$output")"

case $target in
	metal)
		artifact=$output.metal
		reflection=$artifact.reflection-v1.json
		"$SLANGC" "$input" -target metal -DMETAL -matrix-layout-column-major \
			-o "$artifact" -reflection-json "$reflection"
		case $entries in
			*,*) stage=library ;;
			*) stage=${entries%%:*} ;;
		esac
		{
			echo "HPL2_SHADER_ARTIFACT"
			echo "version=1"
			echo "format=msl"
			echo "source=$(basename "$input")"
			echo "stage=$stage"
			echo "entry=$entries"
			echo "reflection=$(basename "$reflection")"
		} > "$artifact.meta"
		test -s "$reflection"
		;;
	spirv)
		artifact=$output.spv
		"$SLANGC" "$input" -target spirv -profile sm_6_6 -emit-spirv-directly \
			-fvk-use-entrypoint-name -fvk-use-scalar-layout -matrix-layout-column-major \
			-o "$artifact"
		;;
	*)
		echo "unknown target '$target'" >&2
		exit 1
		;;
esac

test -s "$artifact"
# slangc may leave an unchanged output alone: keep it newer than its inputs
touch "$artifact"
