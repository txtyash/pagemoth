_pagemoth() {
	local cur=${COMP_WORDS[COMP_CWORD]} prev=${COMP_WORDS[COMP_CWORD-1]}
	case $prev in
		--theme) mapfile -t COMPREPLY < <(compgen -W "auto light dark solarized solarized-light solarized-dark gruvbox gruvbox-light gruvbox-dark kanagawa kanagawa-light kanagawa-dark rose-pine rose-pine-light rose-pine-dark" -- "$cur"); return ;;
		-c|--config) compopt -o default; COMPREPLY=(); return ;;
		-p|--page|--forward) return ;;
	esac
	if [[ $cur == -* ]]; then
		mapfile -t COMPREPLY < <(compgen -W "--page --windows --forward --foreground --remote --replay --command --mcp --config --theme --help --version" -- "$cur")
		return
	fi
	compopt -o filenames
	mapfile -t COMPREPLY < <(compgen -d -- "$cur"; compgen -f -- "$cur" | grep -iE '\.(pdf|epub|cbz|xps|oxps)$')
}
complete -F _pagemoth pagemoth
