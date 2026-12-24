# Home Manager module: programs.pagemoth
self:
{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.programs.pagemoth;
  value = v: if builtins.isBool v then (if v then "yes" else "no") else toString v;
  line = name: v: lib.concatMapStrings (x: "${name} = ${value x}\n") (lib.toList v);
  mimeTypes = [
    "application/pdf"
    "application/epub+zip"
    "application/vnd.comicbook+zip"
  ];
in
{
  options.programs.pagemoth = {
    enable = lib.mkEnableOption "the pagemoth PDF reader";

    package = lib.mkOption {
      type = lib.types.package;
      default = self.packages.${pkgs.stdenv.hostPlatform.system}.default;
      defaultText = lib.literalExpression "pagemoth.packages.\${system}.default";
      description = "The pagemoth package to use.";
    };

    defaultReader = lib.mkOption {
      type = lib.types.bool;
      default = false;
      description = "Open PDF, EPUB and CBZ files with pagemoth. Needs xdg.mimeApps.enable.";
    };

    settings = lib.mkOption {
      type =
        with lib.types;
        let
          atom = oneOf [
            bool
            int
            float
            str
          ];
        in
        attrsOf (either atom (listOf atom));
      default = { };
      example = {
        fit = "content";
        search_dir = [
          "~/Documents"
          "~/papers"
        ];
      };
      description = "Settings for ~/.config/pagemoth/config. Lists repeat the setting.";
    };

    keys = lib.mkOption {
      type = with lib.types; attrsOf (nullOr str);
      default = { };
      example = {
        H = "previous-tab";
        q = null;
      };
      description = "Key mappings. null removes a default mapping.";
    };
  };

  config = lib.mkIf cfg.enable {
    home.packages = [ cfg.package ];

    xdg.configFile."pagemoth/config" = lib.mkIf (cfg.settings != { } || cfg.keys != { }) {
      text =
        lib.concatStrings (lib.mapAttrsToList line cfg.settings)
        + lib.concatStrings (
          lib.mapAttrsToList (k: c: if c == null then "unmap ${k}\n" else "map ${k} ${c}\n") cfg.keys
        );
    };

    xdg.mimeApps.defaultApplications = lib.mkIf cfg.defaultReader (
      lib.genAttrs mimeTypes (_: "pagemoth.desktop")
    );
  };
}
