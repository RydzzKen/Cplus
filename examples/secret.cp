import "secret"

let password = secret.read()
print("Read ${len(password)} bytes; input was hidden.")
