resource "aws_s3_bucket" "b" {
  bucket = "my-${var.name}"
  # comment
}
