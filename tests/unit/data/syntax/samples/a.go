package main

import "fmt"

// main prints a raw string
func main() {
	s := `line one
line two`
	x := 0x1F + 3.5e2
	fmt.Println("hi\n", s, x, 'a')
	/* block
	   comment */
}
