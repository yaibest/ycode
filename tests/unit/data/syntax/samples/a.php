<?php
$name = "World";
echo "Hello, {$name} and $name\n";
$doc = <<<EOT
Dear $name,
EOT;
function f(int $x): int { return $x + 1; } // comment
