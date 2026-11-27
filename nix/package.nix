# plan9port with this branch's acme, devdraw and win changes.
#
# Based on nixpkgs' pkgs/tools/system/plan9port; the source edits that
# derivation makes in postPatch are already committed on this branch.
#
# acme's syntax highlighting loads tree-sitter grammars at run time from
# $acmegrammars (see src/cmd/acme/tsglue.c).  This package builds that
# directory from nixpkgs' tree-sitter-grammars and wraps acme to point at
# it; `grammars` picks the languages.  It is exposed as passthru.grammars,
# for setting $acmegrammars when running an acme built from a checkout.
#
# Use, from a flake whose inputs include this repository (flake = false):
#	pkgs.callPackage "${inputs.plan9port}/nix/package.nix" { src = inputs.plan9port; }
{
  lib,
  stdenv,
  src,
  grammars ? null,
  which,
  perl,
  makeWrapper,
  linkFarm,
  tree-sitter-grammars,
  fontconfig,
  freetype,
  libx11,
  libxext,
  libxt,
  xorgproto,
  darwin,
}:

let
  # name = directory acme looks in = the grammar's tree_sitter_<name>
  defaultGrammars =
    g: with g; {
      c = tree-sitter-c;
      cpp = tree-sitter-cpp;
      rust = tree-sitter-rust;
      go = tree-sitter-go;
      python = tree-sitter-python;
      bash = tree-sitter-bash;
      rocq = tree-sitter-rocq;
      agda = tree-sitter-agda;
      haskell = tree-sitter-haskell;
      ocaml = tree-sitter-ocaml;
      javascript = tree-sitter-javascript;
      typescript = tree-sitter-typescript;
      tsx = tree-sitter-tsx;
      nix = tree-sitter-nix;
      json = tree-sitter-json;
      toml = tree-sitter-toml;
      yaml = tree-sitter-yaml;
      lua = tree-sitter-lua;
      java = tree-sitter-java;
      zig = tree-sitter-zig;
      swift = tree-sitter-swift;
      julia = tree-sitter-julia;
      make = tree-sitter-make;
    };

  grammarDir = linkFarm "acme-tree-sitter-grammars" (
    lib.mapAttrsToList (name: path: { inherit name path; }) (
      (if grammars == null then defaultGrammars else grammars) tree-sitter-grammars
    )
  );
in
stdenv.mkDerivation {
  pname = "plan9port";
  version = "0-acme-mac";
  inherit src;

  postPatch = ''
    substituteInPlace bin/9c \
      --replace-fail '/usr/bin/which uniq' '${which}/bin/which uniq'
  '';

  nativeBuildInputs = [ makeWrapper ];
  buildInputs = [
    perl
    which
  ]
  ++ (
    if !stdenv.hostPlatform.isDarwin then
      [
        fontconfig
        freetype
        libx11
        libxext
        libxt
        xorgproto
      ]
    else
      [ darwin.DarwinTools ]
  );

  configurePhase = ''
    runHook preConfigure
    cat >LOCAL.config <<EOF
    CC9='$(command -v $CC)'
    CFLAGS='$NIX_CFLAGS_COMPILE'
    LDFLAGS='$(for f in $NIX_LDFLAGS; do echo "-Wl,$f"; done | xargs echo)'
    ${lib.optionalString (!stdenv.hostPlatform.isDarwin) "X11='${libxt.dev}/include'"}
    EOF

    # make '9' available in the path so there's some way to find out $PLAN9
    cat >LOCAL.INSTALL <<EOF
    #!$out/plan9/bin/rc
    mkdir $out/bin
    ln -s $out/plan9/bin/9 $out/bin/
    EOF
    chmod +x LOCAL.INSTALL

    patchShebangs .
    runHook postConfigure
  '';

  buildPhase = ''
    runHook preBuild
    PLAN9_TARGET=$out/plan9 ./INSTALL -b
    runHook postBuild
  '';

  installPhase = ''
    runHook preInstall
    mkdir $out
    cp -r . $out/plan9
    cd $out/plan9
    ./INSTALL -c
    # line numbers off by default here; `acme -n` turns them on
    wrapProgram $out/plan9/bin/acme --set-default acmegrammars ${grammarDir} --add-flags -N
    runHook postInstall
  '';

  dontPatchShebangs = true;

  doInstallCheck = true;
  installCheckPhase = ''
    $out/bin/9 rc -c 'echo rc is working.'

    # 9l can find and use its libs
    cd $TMP
    cat >test.c <<EOF
    #include <u.h>
    #include <libc.h>
    #include <thread.h>
    void
    threadmain(int argc, char **argv)
    {
        threadexitsall(nil);
    }
    EOF
    $out/bin/9 9c -o test.o test.c
    $out/bin/9 9l -o test test.o
    ./test
  '';

  passthru.grammars = grammarDir;

  meta = {
    homepage = "https://9fans.github.io/plan9port/";
    description = "Plan 9 from User Space, with acme syntax highlighting and macOS input changes";
    license = lib.licenses.mit;
    mainProgram = "9";
    platforms = lib.platforms.unix;
  };
}
