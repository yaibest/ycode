function f(x::Int)
    s = "value $(x + 1) and $x"
    #= block
    comment =#
    return s
end
