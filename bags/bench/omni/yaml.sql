SELECT src FROM defs WHERE branch='main' AND name IN (
'Yaml.clean_line','Yaml.find_colon_loop','Yaml.strip_comment',
'Yaml.strip_comment_loop','Yaml.unquote') ORDER BY name
