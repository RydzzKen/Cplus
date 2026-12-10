import "secret"

let password = secret.read("Password (hidden): ")
print("Read ${len(password)} bytes; input was hidden.")

let masked = secret.mask("Password (masked): ")
print("Read ${len(masked)} bytes; input was masked.")
