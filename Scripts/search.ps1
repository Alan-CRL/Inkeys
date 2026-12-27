#requires -Version 7.0
[CmdletBinding()]
param(
	[Parameter(Position = 0)]
	[ValidateSet('check', 'sync')]
	[string]$Command = 'check'
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$InkeysDir = Join-Path (Split-Path -Parent $PSScriptRoot) 'Inkeys'
$SettingDir = Join-Path $InkeysDir 'Inkeys/UI/Setting'
$AliasPath = Join-Path $InkeysDir 'src/setting/SearchAliases.jsonc'
$SynonymPath = Join-Path $InkeysDir 'src/setting/SearchSynonyms.jsonc'

function Get-SearchTitles {
	# 生成头的成员名可能经过转换，只认等号右侧的原始路径。
	$header = [IO.File]::ReadAllText((Join-Path $InkeysDir 'IdtI18nKeys.g.h'))
	$keys = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
	foreach ($entry in [regex]::Matches($header, '(?m)^\s*const char\*\s+\w+\s*=\s*"([^"]+)";')) {
		[void]$keys.Add($entry.Groups[1].Value)
	}
	if (!$keys.Count) { throw 'IdtI18nKeys.g.h 中未找到语言键，请检查 i18n.ps1 sync 的生成结果。' }

	$declaration = [regex]::new(@"
(?x) ^\s*
(?: SEARCH_NAMED \s*\(\s* (?<name>[\p{L}_]\w*) \s*, | SEARCH \s*\( )
\s*"(?<id>[^"\\]+)" \s*, \s*(?<page>\w+) \s*, \s*(?<section>\w+) \s*, \s*(?<detail>\w+) \s*,
\s*"(?<title>[^"\\|]+)" \s*, \s*"(?<description>[^"\\]*)" \s*, \s*"(?<options>[^"\\]*)" \s*,
\s*"(?<parent>[^"\\]*)" \s*\) \s* (?: //.* )? \z
"@)
	$names = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
	$targets = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
	$ids = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
	$parents = [Collections.Generic.List[object]]::new()
	$titles = [Collections.Specialized.OrderedDictionary]::new([StringComparer]::Ordinal)
	# 同步导航表中的页面和分组子页，标题键与控件共用一份别名表。
	$navigation = [IO.File]::ReadAllText((Join-Path $SettingDir 'Setting.Navigation.h'))
	$pages = [regex]::Matches($navigation, '(?m)^\s*(?:inline constexpr )?Navigation(?:Entry|Child)\s*\w*\s*\{\s*(?:PageId|Section)::(\w+)\s*,\s*I18nKey\.([\w.]+)\s*,')
	if (!$pages.Count) { throw 'Setting.Navigation.h 中未找到导航项。' }
	foreach ($page in $pages) {
		$key = $page.Groups[2].Value.Replace('.', '/')
		if (!$keys.Contains($key)) { throw "Setting.Navigation.h 引用了未识别的导航键 '$key'。" }
		if (!$targets.Add("navigation/$($page.Groups[1].Value)")) { throw "重复的导航目标 $key" }
		$titles[$key] = $false
	}
	foreach ($file in (Get-ChildItem -LiteralPath $SettingDir -Filter 'Setting.Search*.def' -File | Sort-Object Name)) {
		$number = 0
		foreach ($line in [IO.File]::ReadLines($file.FullName)) {
			$number++
			if ($line -match '^\s*(?://|$)') { continue }
			$location = "$($file.Name)($number)"
			$row = $declaration.Match($line)
			if (!$row.Success) { throw "$location 无效的 SEARCH 或 SEARCH_NAMED 声明。" }
			$fields = $row.Groups
			$name = $fields['name'].Value
			if ($name -and !$names.Add($name)) { throw "$location 重复声明名称 $name" }
			$target = $fields['page'].Value, $fields['section'].Value, $fields['detail'].Value, $fields['id'].Value -join '/'
			if (!$targets.Add($target)) { throw "$location 重复的设置目标 $target" }

			[void]$ids.Add($fields['id'].Value)
			$parent = $fields['parent'].Value
			if ($parent) { $parents.Add(@{ Id = $parent; Location = $location }) }
			$title = $fields['title'].Value
			foreach ($field in 'title', 'description', 'options') {
				$value = $fields[$field].Value
				if (!$value) { continue }
				foreach ($key in $value.Split('|')) {
					if (!$keys.Contains($key)) { throw "$location $field 引用了生成头中不存在的键 '$key'。" }
				}
			}
			# 不同目标可以共用同一标题。按首次出现顺序记录，读到词表中对应项后标为已存在。
			$titles[$title] = $false
		}
	}
	# 父项允许写在后面或另一份声明中。
	foreach ($parent in $parents) {
		if (!$ids.Contains($parent.Id)) { throw "$($parent.Location) 引用了不存在的父项 '$($parent.Id)'。" }
	}
	if (!$titles.Count) { throw 'Setting.Search*.def 中未找到搜索声明。' }
	Write-Host "设置目标 $($targets.Count) 个，标题键 $($titles.Count) 个。"
	return $titles
}

function Get-LocaleStats {
	$header = [IO.File]::ReadAllText((Join-Path $InkeysDir 'IdtI18nLocales.h'))
	$table = [regex]::Match($header, '(?s)std::array<Locale,\s*(\d+)>\s+Locales\s*\{\s*\{(.*?)\}\s*\};')
	$stats = [Collections.Specialized.OrderedDictionary]::new([StringComparer]::Ordinal)
	foreach ($row in [regex]::Matches($table.Groups[2].Value, '\{\s*L"([^"]+)",\s*"\1",')) {
		$stats.Add($row.Groups[1].Value, @{ Covered = 0; Words = 0; Sample = '' })
	}
	if (!$stats.Count -or $stats.Count -ne [int]$table.Groups[1].Value) {
		throw '无法完整读取 IdtI18nLocales.h 的 Locales 语言表。'
	}
	$stats.Add('common', @{ Covered = 0; Words = 0; Sample = '' })
	return $stats
}

function Read-SearchAliases {
	param($Root, $Titles, $Stats)

	# 逐属性遍历，避免反序列化成字典时同名属性相互覆盖。
	if ($Root.ValueKind -ne 'Object') { throw 'SearchAliases.jsonc 根节点必须是对象。' }
	$seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
	foreach ($entry in $Root.EnumerateObject()) {
		$key = $entry.Name
		if (!$seen.Add($key)) { throw "重复标题键 '$key'。" }
		if ($entry.Value.ValueKind -ne 'Object') { throw "'$key' 必须是对象。" }
		$active = $Titles.Contains($key)
		if ($active) { $Titles[$key] = $true }
		else {
			Write-Warning "失效标题键 '$key'，请手动迁移或移除。"
			$key
		}

		$languages = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
		foreach ($property in $entry.Value.EnumerateObject()) {
			$tag = $property.Name
			if (!$Stats.Contains($tag)) { throw "'$key' 的语言标签 '$tag' 无效。" }
			if (!$languages.Add($tag)) { throw "'$key' 的语言标签 '$tag' 重复。" }
			if ($property.Value.ValueKind -ne 'Array') { throw "'$key' 的 '$tag' 必须是数组。" }
			$words = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
			foreach ($item in $property.Value.EnumerateArray()) {
				if ($item.ValueKind -ne 'String' -or [string]::IsNullOrWhiteSpace($item.GetString())) {
					throw "'$key' 的 '$tag' 别名必须是非空白字符串。"
				}
				$word = $item.GetString().Trim()
				if (!$words.Add($word)) { throw "'$key' 的 '$tag' 出现重复别名 '$word'。" }
			}
			if ($active -and $words.Count) {
				if (!$Stats[$tag].Sample) { $Stats[$tag].Sample = " 样例「$($property.Value[0].GetString())」→ $key" }
				$Stats[$tag].Covered++
				$Stats[$tag].Words += $words.Count
			}
		}
	}
}

function Read-SearchSynonyms {
	param($Root, $Stats)

	if ($Root.ValueKind -ne 'Object') { throw 'SearchSynonyms.jsonc 根节点必须是对象。' }
	$languages = [Collections.Generic.HashSet[string]]::new([StringComparer]::Ordinal)
	$groups = 0
	$total = 0
	foreach ($entry in $Root.EnumerateObject()) {
		$tag = $entry.Name
		if ($tag -eq 'common' -or !$Stats.Contains($tag)) { throw "同义词语言标签 '$tag' 无效。" }
		if (!$languages.Add($tag)) { throw "同义词语言标签 '$tag' 重复。" }
		if ($entry.Value.ValueKind -ne 'Array' -or !$entry.Value.GetArrayLength()) {
			throw "'$tag' 的同义词组必须是非空数组。"
		}

		# 同一语言中的词只能属于一个组，避免双向替换时出现歧义。
		$words = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
		$number = 0
		foreach ($group in $entry.Value.EnumerateArray()) {
			$number++
			$location = "'$tag' 第 $number 组"
			if ($group.ValueKind -ne 'Array' -or $group.GetArrayLength() -lt 2) {
				throw "$location 必须是至少包含两个同义词的数组。"
			}
			foreach ($item in $group.EnumerateArray()) {
				if ($item.ValueKind -ne 'String') { throw "$location 的同义词必须是字符串。" }
				# 与搜索一致，合并全半角、连续空白和连字符的变体。
				$word = ($item.GetString().Normalize([Text.NormalizationForm]::FormKC) -replace '[\s_\u2010-\u2014-]+', ' ').Trim()
				if (!$word) { throw "$location 的同义词不能为空。" }
				if (!$words.Add($word)) { throw "$location 出现重复同义词 '$word'。" }
			}
		}
		$groups += $number
		$total += $words.Count
	}
	foreach ($tag in $Stats.Keys) {
		if ($tag -ne 'common' -and !$languages.Contains($tag)) { throw "SearchSynonyms.jsonc 缺少语言 '$tag'。" }
	}
	Write-Host "同义词覆盖 $($languages.Count) 种语言，共 $groups 组、$total 个词。"
}

function Add-MissingTitles {
	param([string]$Text, [string[]]$Missing)

	# 已验证每个标题的值都是对象。跳过字符串和注释，找到根对象的右括号和最后一个值或尾逗号。
	$last = $null
	foreach ($token in [regex]::Matches($Text, '"(?:[^"\\]|\\.)*"|//[^\r\n]*|/\*[\s\S]*?\*/|(?<mark>[{},])')) {
		if ($token.Groups['mark'].Success) {
			$previous = $last
			$last = $token
		}
	}
	$newline = [regex]::Match($Text, '\r\n|\n|\r').Value
	if (!$newline) { $newline = "`r`n" }
	$indent = [regex]::Match($Text, '(?m)^[ \t]+(?=")').Value
	if (!$indent) { $indent = '  ' }
	$lines = @(foreach ($key in $Missing) { $indent + '"' + $key + '": {}' })
	$offset = $Text.LastIndexOf("`n", $last.Index) + 1
	if ($Text.Substring($offset, $last.Index - $offset).Trim()) {
		$offset = $last.Index
		$lines[0] = $newline + $lines[0]
	}
	$Text = $Text.Insert($offset, ($lines -join (',' + $newline)) + $newline)
	if ($previous.Value -eq '}') { $Text = $Text.Insert($previous.Index + 1, ',') }
	return $Text
}

$titles = Get-SearchTitles
$stats = Get-LocaleStats
$source = "{`r`n}`r`n"
$encoding = [Text.UTF8Encoding]::new($false, $true)
if (Test-Path -LiteralPath $AliasPath) {
	$reader = [IO.StreamReader]::new($AliasPath, $encoding, $true)
	try {
		$source = $reader.ReadToEnd()
		$encoding = $reader.CurrentEncoding
	}
	finally { $reader.Dispose() }
}
elseif ($Command -eq 'check') { throw "找不到 $AliasPath，请先运行 search.ps1 sync。" }

$options = [System.Text.Json.JsonDocumentOptions]@{ CommentHandling = 'Skip'; AllowTrailingCommas = $true }
$document = [System.Text.Json.JsonDocument]::Parse($source, $options)
try { $stale = @(Read-SearchAliases $document.RootElement $titles $stats) }
finally { $document.Dispose() }

$synonyms = [IO.File]::ReadAllText($SynonymPath, [Text.UTF8Encoding]::new($false, $true))
$document = [System.Text.Json.JsonDocument]::Parse($synonyms, $options)
try { Read-SearchSynonyms $document.RootElement $stats }
finally { $document.Dispose() }

$missing = @($titles.Keys | Where-Object { !$titles[$_] })
if ($Command -eq 'sync' -and $missing.Count) {
	$updated = Add-MissingTitles $source $missing
	[System.Text.Json.JsonDocument]::Parse($updated, $options).Dispose()
	[void][IO.Directory]::CreateDirectory((Split-Path -Parent $AliasPath))
	[IO.File]::WriteAllText($AliasPath, $updated, $encoding)
	Write-Host "[sync] 已向 SearchAliases.jsonc 补入 $($missing.Count) 个空对象。"
}
elseif ($missing.Count) { Write-Host "[check] $($missing.Count) 个标题尚无词表条目，可用 sync 补齐。" }

foreach ($tag in $stats.Keys) {
	$summary = $stats[$tag]
	Write-Host "[$tag] 覆盖 $($summary.Covered)/$($titles.Count) 个标题，别名 $($summary.Words) 个。$($summary.Sample)"
}
if ($Command -eq 'check' -and $stale.Count) { throw "存在 $($stale.Count) 个失效标题键。" }
