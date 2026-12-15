# shop: three services and their system map

`orders` takes orders over HTTP and keeps the orders table. `billing` reads new orders and charges them
through Stripe. `reports` reads orders and has a model write a weekly summary under `reports/`.

Each folder has a `vow.policy`. Draw what the whole system may do:

```
vowc map orders billing reports -o map.html
```

The map is compiled from the policies, and each service is checked against its own, so the picture is
what the services can do, not what someone believes they do.
