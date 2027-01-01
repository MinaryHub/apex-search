#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
VERSION="$(tr -d '[:space:]' < "$ROOT/VERSION")"
LIB_PROJ="$ROOT/csharp/MinaryHub.ApexSearch/MinaryHub.ApexSearch.csproj"
EX_PROJ="$ROOT/csharp/Examples/ApexSearch.Example.csproj"

if [ ! -f "$ROOT/build/libapex_search.so" ]; then
    make -C "$ROOT" c_lib
fi

EMPTY_SRC="$(mktemp -d)"
trap 'rm -rf "$EMPTY_SRC"' EXIT

echo "[C#] Restoring offline and building MinaryHub.ApexSearch v$VERSION..."
dotnet restore "$EX_PROJ" --source "$EMPTY_SRC"
dotnet build "$EX_PROJ" -c Release --no-restore

echo "[C#] Running Native P/Invoke + Pure Managed .NET 8 parity suite..."
dotnet "$ROOT/csharp/Examples/bin/Release/net8.0/ApexSearch.Example.dll"

echo "[C#] Packing NuGet package MinaryHub.ApexSearch.$VERSION.nupkg..."
dotnet pack "$LIB_PROJ" -c Release --no-restore --no-build -o "$ROOT/build/csharp"

mkdir -p "$ROOT/build/csharp/dll"
cp "$ROOT/csharp/MinaryHub.ApexSearch/bin/Release/net8.0/MinaryHub.ApexSearch.dll" "$ROOT/build/csharp/dll/"
cp "$ROOT/csharp/MinaryHub.ApexSearch/bin/Release/net8.0/MinaryHub.ApexSearch.xml" "$ROOT/build/csharp/dll/"
mkdir -p "$ROOT/build/csharp/dll/runtimes/linux-x64/native"
cp "$ROOT/build/libapex_search.so" "$ROOT/build/csharp/dll/runtimes/linux-x64/native/"

ls -lh "$ROOT/build/csharp/MinaryHub.ApexSearch.$VERSION.nupkg" "$ROOT/build/csharp/dll/MinaryHub.ApexSearch.dll"
